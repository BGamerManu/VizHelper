// C++ port of Viz2.0/lib/flux.lua (rxi, MIT) and Viz2.0/lib/timer.lua (hump.timer, Matthias Richter, MIT).
#include "bb/tween.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bb {
namespace {

constexpr double PI = 3.14159265358979323846;

using Curve = double (*)(double);
// mode: how the base curve is composed. flux only uses In, Out, InOut.
enum Mode { In, Out, InOut, OutIn };

double linear(double p) { return p; }
double quad(double p) { return p * p; }
double cubic(double p) { return p * p * p; }
double quart(double p) { return p * p * p * p; }
double quint(double p) { return p * p * p * p * p; }
double expo(double p) { return std::pow(2.0, 10 * (p - 1)); }
double fluxSine(double p) { return -std::cos(p * (PI * .5)) + 1; }
double fluxCirc(double p) { return -(std::sqrt(1 - (p * p)) - 1); }
double fluxBack(double p) { return p * p * (2.7 * p - 1.7); }
double fluxElastic(double p) { return -(std::pow(2.0, 10 * (p - 1)) * std::sin((p - 1.075) * (PI * 2) / .3)); }

// hump writes a few of them differently
double humpSine(double s) { return 1 - std::cos(s * PI / 2); }
double humpCirc(double s) { return 1 - std::sqrt(1 - s * s); }
double humpBack(double s) { return s * s * ((1.70158 + 1) * s - 1.70158); }
double humpBounce(double s) {
    const double a = 7.5625, b = 1 / 2.75;
    return std::min({a * std::pow(s, 2), a * std::pow(s - 1.5 * b, 2) + .75, a * std::pow(s - 2.25 * b, 2) + .9375,
                     a * std::pow(s - 2.625 * b, 2) + .984375});
}
double humpElastic(double s) {
    const double amp = 1, period = .3;
    return (-amp * std::sin(2 * PI / period * (s - 1) - std::asin(1 / amp))) * std::pow(2.0, 10 * (s - 1));
}

struct Named {
    const char* name;
    Curve fn;
};

Curve findCurve(const Named* first, const Named* last, const char* name, size_t len) {
    for (; first != last; ++first)
        if (std::strlen(first->name) == len && std::memcmp(first->name, name, len) == 0) return first->fn;
    return nullptr;
}

// "linear" or <curve>in / <curve>out / <curve>inout
bool parseFlux(const char* name, Curve& fn, Mode& mode) {
    static const Named curves[] = {{"quad", quad},     {"cubic", cubic},    {"quart", quart},
                                   {"quint", quint},   {"expo", expo},      {"sine", fluxSine},
                                   {"circ", fluxCirc}, {"back", fluxBack},  {"elastic", fluxElastic}};
    if (!name) return false;
    if (std::strcmp(name, "linear") == 0) {
        fn = linear;
        mode = In;
        return true;
    }
    const size_t n = std::strlen(name);
    static const struct { const char* suffix; Mode mode; } suffixes[] = {{"inout", InOut}, {"in", In}, {"out", Out}};
    for (const auto& s : suffixes) {
        const size_t k = std::strlen(s.suffix);
        if (n <= k || std::strcmp(name + n - k, s.suffix) != 0) continue;
        if (Curve c = findCurve(std::begin(curves), std::end(curves), name, n - k)) {
            fn = c;
            mode = s.mode;
            return true;
        }
    }
    return false;
}

// <curve>, in-<curve>, out-<curve>, in-out-<curve>, out-in-<curve>
bool parseHump(const char* name, Curve& fn, Mode& mode) {
    static const Named curves[] = {{"linear", linear},   {"quad", quad},           {"cubic", cubic},
                                   {"quart", quart},     {"quint", quint},         {"sine", humpSine},
                                   {"expo", expo},       {"circ", humpCirc},       {"back", humpBack},
                                   {"bounce", humpBounce}, {"elastic", humpElastic}};
    if (!name) name = "linear";
    mode = In;
    static const struct { const char* prefix; Mode mode; } prefixes[] = {
        {"in-out-", InOut}, {"out-in-", OutIn}, {"in-", In}, {"out-", Out}};
    for (const auto& p : prefixes) {
        const size_t k = std::strlen(p.prefix);
        if (std::strncmp(name, p.prefix, k) == 0) {
            name += k;
            mode = p.mode;
            break;
        }
    }
    fn = findCurve(std::begin(curves), std::end(curves), name, std::strlen(name));
    return fn != nullptr;
}

double fluxEase(Curve f, Mode mode, double p) {
    if (mode == In) return f(p);
    if (mode == Out) {
        p = 1 - p;
        return 1 - f(p);
    }
    p = p * 2;
    if (p < 1) return .5 * f(p);
    p = 2 - p;
    return .5 * (1 - f(p)) + .5;
}

double humpEase(Curve f, Mode mode, double s) {
    auto out = [f](double x) { return 1 - f(1 - x); };
    switch (mode) {
        case In: return f(s);
        case Out: return out(s);
        case InOut: return (s < .5 ? f(2 * s) : 1 + out(2 * s - 1)) * .5;
        default: return (s < .5 ? out(2 * s) : 1 + f(2 * s - 1)) * .5;
    }
}

}  // namespace

// ---------------------------------------------------------------- flux

struct Tween {
    struct Var {
        double* ptr;
        double to, start, diff;
        std::shared_ptr<void> keep;
    };
    Flux* parent = nullptr;
    double rate = 0, progress = 0, delay = 0;
    Curve curve = quad;  // "quadout"
    Mode mode = Out;
    bool inited = false;
    std::vector<Var> vars;
    std::function<void()> oncomplete;
};

TweenRef& TweenRef::ease(const char* name) {
    Curve f;
    Mode m;
    if (t_ && parseFlux(name, f, m)) {  // unknown name: flux raises, here it is ignored
        t_->curve = f;
        t_->mode = m;
    }
    return *this;
}

TweenRef& TweenRef::delay(double seconds) {
    if (t_) t_->delay = seconds;
    return *this;
}

TweenRef& TweenRef::oncomplete(std::function<void()> fn) {
    if (!t_ || !fn) return *this;
    if (auto old = t_->oncomplete)
        t_->oncomplete = [old, fn] {
            old();
            fn();
        };
    else
        t_->oncomplete = std::move(fn);
    return *this;
}

void TweenRef::stop() {
    if (t_ && t_->parent) t_->parent->remove(t_.get());
}

TweenRef Flux::to(double seconds, Targets targets) {
    auto t = std::make_shared<Tween>();
    t->parent = this;
    t->rate = seconds > 0 ? 1 / seconds : 0;
    t->progress = seconds > 0 ? 0 : 1;
    for (auto& v : targets)
        if (v.ptr) t->vars.push_back({v.ptr, v.to, 0, 0, std::move(v.keep)});
    tweens_.push_back(t);
    return TweenRef(t);
}

void Flux::remove(const Tween* t) {
    for (size_t i = 0; i < tweens_.size(); ++i)
        if (tweens_[i].get() == t) {
            tweens_[i] = tweens_.back();  // swap-remove, as flux does: it decides the update order
            tweens_.pop_back();
            return;
        }
}

void Flux::update(double dt) {
    for (size_t i = tweens_.size(); i-- > 0;) {
        if (i >= tweens_.size()) continue;  // a callback stopped several tweens (flux would raise)
        const std::shared_ptr<Tween> t = tweens_[i];
        if (t->delay > 0) {
            t->delay -= dt;
            continue;
        }
        if (!t->inited) {
            // conflicting variables: this tween takes them away from the ones already running
            for (auto& other : tweens_) {
                if (!other->inited) continue;
                auto& ov = other->vars;
                ov.erase(std::remove_if(ov.begin(), ov.end(),
                                        [&t](const Tween::Var& a) {
                                            for (const auto& b : t->vars)
                                                if (a.ptr == b.ptr) return true;
                                            return false;
                                        }),
                         ov.end());
            }
            for (auto& v : t->vars) {
                v.start = *v.ptr;
                v.diff = v.to - v.start;
            }
            t->inited = true;
        }
        t->progress += t->rate * dt;
        const double p = t->progress;
        const double x = p >= 1 ? 1 : fluxEase(t->curve, t->mode, p);
        for (const auto& v : t->vars) *v.ptr = v.start + x * v.diff;
        if (p >= 1) {
            tweens_[i] = tweens_.back();
            tweens_.pop_back();
            if (auto fn = t->oncomplete) fn();  // copy: the callback may touch its own tween
        }
    }
}

// ---------------------------------------------------------------- hump.timer

struct TimerGroup::Handle {
    TimerHandle id = 0;
    bool alive = true;  // false once cancelled, cleared or finished
    double time = 0, limit = 0;
    std::function<void(double)> during;
    std::function<void()> after;
};

TimerHandle TimerGroup::after(double delay, std::function<void()> fn) {
    auto h = std::make_shared<Handle>();
    h->id = ++next_;
    h->limit = delay;
    h->after = std::move(fn);
    handles_.push_back(h);
    return h->id;
}

TimerHandle TimerGroup::tween(double len, Targets targets, const char* method, std::function<void()> after) {
    Curve f;
    Mode m;
    if (!parseHump(method, f, m)) return 0;  // hump raises before registering anything

    struct Payload {
        double* ptr;
        double delta;
        std::shared_ptr<void> keep;
    };
    std::vector<Payload> payload;
    for (auto& v : targets)
        if (v.ptr) payload.push_back({v.ptr, v.to - *v.ptr, std::move(v.keep)});

    const TimerHandle id = this->after(len, std::move(after));
    double t = 0, last_s = 0;
    handles_.back()->during = [=](double dt) mutable {
        t = t + dt;
        const double q = t / len;
        const double s = humpEase(f, m, q < 1 ? q : 1);
        const double ds = s - last_s;
        last_s = s;
        for (const auto& info : payload) *info.ptr = *info.ptr + info.delta * ds;
    };
    return id;
}

void TimerGroup::cancel(TimerHandle handle) {
    for (auto it = handles_.begin(); it != handles_.end(); ++it)
        if ((*it)->id == handle) {
            (*it)->alive = false;
            handles_.erase(it);
            return;
        }
}

void TimerGroup::clear() {
    for (auto& h : handles_) h->alive = false;
    handles_.clear();
}

void TimerGroup::update(double dt) {
    // timers may create or remove timers: walk a snapshot, new ones start next frame
    // (hump walks it with pairs(), in no particular order; here it is creation order)
    const auto to_update = handles_;
    for (const auto& h : to_update) {
        if (!h->alive) continue;
        h->time += dt;
        if (h->during) h->during(dt);
        if (h->time >= h->limit) {  // count is always 1 (no every() here)
            if (h->after) h->after();
            cancel(h->id);
        }
    }
}

}  // namespace bb
