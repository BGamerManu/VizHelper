// lib/sock.lua on ENet, as lua-enet drives it.
#include "bb/net.hpp"

#include <enet/enet.h>

#include <cstdlib>
#include <map>
#include <vector>

namespace bb {

namespace {

bool enetReady() {
    static const bool ok = enet_initialize() == 0;
    return ok;
}

struct Listener {
    std::map<std::string, std::vector<NetHandler>> triggers;

    void trigger(const std::string& event, const Value& data) const {
        auto it = triggers.find(event);
        if (it == triggers.end()) return;
        const std::vector<NetHandler> handlers = it->second;  // a handler may add handlers
        for (const NetHandler& handler : handlers) {
            try {
                handler(data);
            } catch (const std::exception&) {  // Lua would show the error screen: carry on instead
            }
        }
    }
};

// One pass of sock.lua's update(). `host` is re-read every time: a handler may replace it.
void service(ENetHost*& host, const Listener& listener) {
    ENetEvent event;
    while (host && enet_host_service(host, &event, 0) > 0) {
        if (event.type == ENET_EVENT_TYPE_CONNECT) {
            listener.trigger("connect", Value(static_cast<double>(event.data)));
        } else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
            listener.trigger("disconnect", Value(static_cast<double>(event.data)));
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            Value message;
            bool ok = false;
            try {
                const std::string bytes(reinterpret_cast<const char*>(event.packet->data), event.packet->dataLength);
                ok = bitserLoads(bytes, message);
            } catch (const std::exception&) {
            }
            enet_packet_destroy(event.packet);
            // As in sock.lua a peer may send any name, "connect" and "disconnect" included
            if (ok && message.at(1).isString()) listener.trigger(message.at(1).str(), message.at(2));
        }
    }
}

// As the ENet 1.3.13 inside LOVE, which accepts more spellings of an address than 1.3.18 does
int setHost(ENetAddress& address, const char* name) {
    const hostent* host = gethostbyname(name);
    if (host && host->h_addrtype == AF_INET) {
        address.host = *reinterpret_cast<const enet_uint32*>(host->h_addr_list[0]);
        return 0;
    }
    const unsigned long ip = inet_addr(name);
    if (ip == INADDR_NONE) return -1;
    address.host = ip;
    return 0;
}

}  // namespace

struct Server::Impl {
    ENetHost* host = nullptr;
    Listener listener;
};

Server::Server() : impl_(new Impl) {}

Server::~Server() {
    if (impl_->host) enet_host_destroy(impl_->host);
}

bool Server::listen(int port) {
    if (!enetReady() || port < 0 || port > 65535) return false;
    if (impl_->host) enet_host_destroy(impl_->host);
    ENetAddress address;
    address.host = ENET_HOST_ANY;
    address.port = static_cast<enet_uint16>(port);
    impl_->host = enet_host_create(&address, 64, 1, 0, 0);
    return impl_->host != nullptr;
}

void Server::on(const std::string& event, NetHandler handler) {
    impl_->listener.triggers[event].push_back(std::move(handler));
}

void Server::update() { service(impl_->host, impl_->listener); }

struct Client::Impl {
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
    Listener listener;

    void close() {  // no notification to the server, as when Lua collects the host
        if (host) enet_host_destroy(host);
        host = nullptr;
        peer = nullptr;
    }
};

Client::Client() : impl_(new Impl) {}

Client::~Client() { impl_->close(); }

bool Client::connect(const std::string& address, int port, std::string& error) {
    impl_->close();
    if (!enetReady() || !(impl_->host = enet_host_create(nullptr, 64, 1, 0, 0))) {
        error = "Failed to create host";
        return false;
    }
    // lua-enet parses "address:port", so the first ':' ends the host name
    const std::string joined = address + ":" + std::to_string(port);
    const size_t colon = joined.find(':');
    const std::string name = joined.substr(0, colon);
    const std::string service = joined.substr(colon + 1);
    ENetAddress target;
    if (name.size() >= 128) error = "Hostname too long";
    else if (service.size() >= 32) error = "Port number too long";
    else if (name.empty()) error = "Failed to parse address";
    else if (name != "*" && setHost(target, name.c_str()) != 0) error = "Failed to resolve host name";
    else {
        if (name == "*") target.host = ENET_HOST_ANY;
        target.port = static_cast<enet_uint16>(std::atoi(service.c_str()));
        impl_->peer = enet_host_connect(impl_->host, &target, 1, 0);
        if (impl_->peer) return true;
        error = "Failed to create peer";
    }
    return false;
}

void Client::on(const std::string& event, NetHandler handler) {
    impl_->listener.triggers[event].push_back(std::move(handler));
}

void Client::send(const std::string& event, const Value& data) {
    if (!impl_->peer) return;
    const std::string message = bitserDumps(Value::list({Value(event), data}));
    ENetPacket* packet = enet_packet_create(message.data(), message.size(), ENET_PACKET_FLAG_RELIABLE);
    // ENet refuses the packet when the peer is not connected
    if (packet && enet_peer_send(impl_->peer, 0, packet) < 0) enet_packet_destroy(packet);
}

void Client::disconnect() {
    if (impl_->peer) enet_peer_disconnect(impl_->peer, 0);
}

void Client::update() { service(impl_->host, impl_->listener); }

}  // namespace bb
