// The two animation libraries of Viz2.0 with the same behaviour: Flux = lib/flux.lua, TimerGroup = lib/timer.lua (hump).
// All Lua numbers are double here.
#pragma once
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace bb {

using Rgba = std::array<double, 4>;
// A Lua colour table. Copying the pointer shares the table (as `a.col = ThemeColor` does); assigning a new rgba()
// detaches running tweens from that field (as assigning a new table does).
using Col = std::shared_ptr<Rgba>;
inline Col rgba(double r, double g, double b, double a = 1) { return std::make_shared<Rgba>(Rgba{r, g, b, a}); }

struct Target {
    double* ptr;                 // the value being animated
    double to;                   // where it ends
    std::shared_ptr<void> keep;  // keeps a colour table alive while it is animated
};
using Targets = std::vector<Target>;
inline Targets colorTo(const Col& c, double r, double g, double b, double a) {
    return {{&(*c)[0], r, c}, {&(*c)[1], g, c}, {&(*c)[2], b, c}, {&(*c)[3], a, c}};
}
inline Targets colorTo(const Col& c, const Col& to) { return colorTo(c, (*to)[0], (*to)[1], (*to)[2], (*to)[3]); }

struct Tween;

class TweenRef {
public:
    TweenRef() = default;
    explicit TweenRef(std::shared_ptr<Tween> t) : t_(std::move(t)) {}
    TweenRef& ease(const char* name);  // "linear", "quadout" (default), "cubicin/out/inout", "quartin/out", ...
    TweenRef& delay(double seconds);
    TweenRef& oncomplete(std::function<void()> fn);  // chains, like flux
    void stop();
    explicit operator bool() const { return t_ != nullptr; }

private:
    std::shared_ptr<Tween> t_;
};

class Flux {
public:
    TweenRef to(double seconds, Targets targets);  // Anim.to(obj, time, vars); empty targets is a plain delay
    void update(double dt);

private:
    void remove(const Tween* t);
    std::vector<std::shared_ptr<Tween>> tweens_;
    friend class TweenRef;
};

using TimerHandle = unsigned;  // 0 is never a valid handle

class TimerGroup {
public:
    TimerHandle after(double delay, std::function<void()> fn);
    // Timer.tween(len, subject, target, method, after): relative (delta) tween as in hump.timer.
    // method is "linear", "in-out-cubic", "out-quad", ... The deltas are taken when tween() is called.
    TimerHandle tween(double len, Targets targets, const char* method = "linear", std::function<void()> after = {});
    void cancel(TimerHandle handle);
    void clear();
    void update(double dt);

private:
    struct Handle;
    std::vector<std::shared_ptr<Handle>> handles_;
    TimerHandle next_ = 0;
};

}  // namespace bb
