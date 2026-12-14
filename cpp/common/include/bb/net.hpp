// ENet transport with the behaviour of lib/sock.lua: a message is bitserDumps({eventName, data}), sent reliable on
// channel 0. The C++ programs must interoperate with the Lua ones.
#pragma once
#include <functional>
#include <memory>
#include <string>

#include "bb/value.hpp"

namespace bb {

// Events: "connect" (data = the ENet event number), "disconnect", and the names sent by the peer.
using NetHandler = std::function<void(const Value& data)>;

class Server {
public:
    Server();
    ~Server();
    // Listen on "*":port, 64 peers, 1 channel. false if the port cannot be opened (then update() does nothing).
    bool listen(int port);
    void on(const std::string& event, NetHandler handler);  // several handlers per event are allowed
    void update();                                          // service all pending events, never blocks

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Client {
public:
    Client();
    ~Client();
    // Creates the host and starts connecting (completes in a later update()). false with a message if the address
    // cannot be resolved or the host cannot be created.
    bool connect(const std::string& address, int port, std::string& error);
    void on(const std::string& event, NetHandler handler);
    void send(const std::string& event, const Value& data = Value());  // ignored when not connected
    void disconnect();  // graceful: "disconnect" fires from a later update()
    void update();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace bb
