#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <enet/enet.h>
#include <limits>
#include <map>

namespace bgt {
namespace {
class NetworkEvent {
    mutable std::atomic<int> refs{1};

  public:
    int type = 0;
    asUINT peer = 0;
    int channel = 0;
    std::string message;
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    NetworkEvent &assign(const NetworkEvent &other) {
        type = other.type;
        peer = other.peer;
        channel = other.channel;
        message = other.message;
        return *this;
    }
    int getType() const {
        return type;
    }
    asUINT getPeer() const {
        return peer;
    }
    int getChannel() const {
        return channel;
    }
    std::string getMessage() const {
        return message;
    }
};
NetworkEvent *newEvent() {
    return new NetworkEvent;
}
class Network {
    mutable std::atomic<int> refs{1};
    mutable ENetHost *host = nullptr;
    mutable std::map<asUINT, ENetPeer *> peers;
    mutable asUINT nextId = 1;
    ENetPeer *lookup(asUINT id) const {
        auto found = peers.find(id);
        return found == peers.end() ? nullptr : found->second;
    }
    asUINT identify(ENetPeer *peer) const {
        for (auto [id, value] : peers)
            if (value == peer)
                return id;
        asUINT id = nextId++;
        if (!id)
            id = nextId++;
        peers[id] = peer;
        return id;
    }

  public:
    ~Network() {
        destroy();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool setupServer(int port, int channels, int maximum) const {
        destroy();
        if (port < 0 || port > 65535 || channels < 1 || channels > 100 || maximum < 1 || maximum > 4000)
            return false;
        ENetAddress address{ENET_HOST_ANY, static_cast<enet_uint16>(port)};
        host = enet_host_create(&address, maximum, channels, 0, 0);
        return host != nullptr;
    }
    bool setupClient(int channels, int maximum) const {
        destroy();
        if (channels < 1 || channels > 100 || maximum < 1 || maximum > 4000)
            return false;
        host = enet_host_create(nullptr, maximum, channels, 0, 0);
        return host != nullptr;
    }
    asUINT connect(const std::string &name, int port) const {
        if (!host || port < 0 || port > 65535)
            return 0;
        ENetAddress address{};
        address.port = static_cast<enet_uint16>(port);
        if (enet_address_set_host(&address, name.c_str()))
            return 0;
        auto *peer = enet_host_connect(host, &address, host->channelLimit, 0);
        if (!peer)
            return 0;
        return identify(peer);
    }
    bool send(asUINT id, const std::string &message, int channel, bool reliable) const {
        if (!host || channel < 0 || static_cast<size_t>(channel) >= host->channelLimit)
            return false;
        auto *peer = id ? lookup(id) : nullptr;
        if (id && (!peer || peer->state != ENET_PEER_STATE_CONNECTED))
            return false;
        auto *packet =
            enet_packet_create(message.data(), message.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if (!packet)
            return false;
        if (id) {
            if (enet_peer_send(peer, static_cast<enet_uint8>(channel), packet) < 0) {
                enet_packet_destroy(packet);
                return false;
            }
        } else
            enet_host_broadcast(host, static_cast<enet_uint8>(channel), packet);
        enet_host_flush(host);
        return true;
    }
    bool reliable(asUINT id, const std::string &data, int channel) const {
        return send(id, data, channel, true);
    }
    bool unreliable(asUINT id, const std::string &data, int channel) const {
        return send(id, data, channel, false);
    }
    NetworkEvent *request() const {
        auto *result = new NetworkEvent;
        if (!host)
            return result;
        ENetEvent event{};
        if (enet_host_service(host, &event, 0) <= 0)
            return result;
        result->peer = identify(event.peer);
        if (event.type == ENET_EVENT_TYPE_CONNECT)
            result->type = 1;
        else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            result->type = 2;
            result->channel = event.channelID;
            result->message.assign(reinterpret_cast<char *>(event.packet->data), event.packet->dataLength);
            enet_packet_destroy(event.packet);
        } else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
            result->type = 3;
            peers.erase(result->peer);
        }
        return result;
    }
    double roundTrip(asUINT id) const {
        auto *peer = lookup(id);
        return peer ? peer->roundTripTime : -1;
    }
    CScriptArray *peerList() const {
        auto *result = CScriptArray::Create(active->engine->GetTypeInfoByDecl("array<uint>"));
        for (auto [id, peer] : peers)
            if (peer->state == ENET_PEER_STATE_CONNECTED) {
                asUINT value = id;
                result->InsertLast(&value);
            }
        return result;
    }
    std::string address(asUINT id) const {
        auto *peer = lookup(id);
        if (!peer)
            return {};
        char buffer[256]{};
        if (enet_address_get_host_ip(&peer->address, buffer, sizeof buffer))
            return {};
        return buffer;
    }
    bool bandwidth(double incoming, double outgoing) const {
        if (!host || !std::isfinite(incoming) || !std::isfinite(outgoing) || incoming < 0 || outgoing < 0 ||
            incoming > UINT32_MAX || outgoing > UINT32_MAX)
            return false;
        enet_host_bandwidth_limit(host, static_cast<enet_uint32>(incoming),
                                  static_cast<enet_uint32>(outgoing));
        return true;
    }
    bool softly(asUINT id) const {
        auto *peer = lookup(id);
        if (!peer)
            return false;
        enet_peer_disconnect_later(peer, 0);
        return true;
    }
    bool disconnect(asUINT id) const {
        auto *peer = lookup(id);
        if (!peer)
            return false;
        enet_peer_disconnect(peer, 0);
        enet_host_flush(host);
        return true;
    }
    bool forceDisconnect(asUINT id) const {
        auto *peer = lookup(id);
        if (!peer)
            return false;
        enet_peer_disconnect_now(peer, 0);
        peers.erase(id);
        return true;
    }
    bool destroy() const {
        if (host)
            enet_host_destroy(host);
        host = nullptr;
        peers.clear();
        nextId = 1;
        return true;
    }
    int connected() const {
        return host ? static_cast<int>(host->connectedPeers) : 0;
    }
    double sent() const {
        return host ? host->totalSentData : 0;
    }
    double received() const {
        return host ? host->totalReceivedData : 0;
    }
};
Network *factory() {
    static bool initialized = enet_initialize() == 0;
    if (!initialized) {
        exception("Cannot initialize ENet");
        return nullptr;
    }
    return new Network;
}
int none = 0, connectEvent = 1, receiveEvent = 2, disconnectEvent = 3;
} // namespace
void registerNetwork(asIScriptEngine *e) {
    for (auto [name, value] :
         std::vector<std::pair<const char *, int *>>{{"EVENT_NONE", &none},
                                                     {"EVENT_CONNECT", &connectEvent},
                                                     {"EVENT_RECEIVE", &receiveEvent},
                                                     {"EVENT_DISCONNECT", &disconnectEvent}})
        checked(e->RegisterGlobalProperty((std::string("const int ") + name).c_str(), value), name);
    for (auto [name, value] :
         std::vector<std::pair<const char *, int *>>{{"event_none", &none},
                                                     {"event_connect", &connectEvent},
                                                     {"event_receive", &receiveEvent},
                                                     {"event_disconnect", &disconnectEvent}})
        checked(e->RegisterGlobalProperty((std::string("const int ") + name).c_str(), value), name);
    checked(e->RegisterObjectType("network_event", 0, asOBJ_REF), "network_event");
    checked(e->RegisterObjectBehaviour("network_event", asBEHAVE_FACTORY, "network_event@ f()",
                                       asFUNCTION(newEvent), asCALL_CDECL),
            "network event factory");
    checked(e->RegisterObjectBehaviour("network_event", asBEHAVE_ADDREF, "void f()",
                                       asMETHOD(NetworkEvent, addRef), asCALL_THISCALL),
            "network event addref");
    checked(e->RegisterObjectBehaviour("network_event", asBEHAVE_RELEASE, "void f()",
                                       asMETHOD(NetworkEvent, release), asCALL_THISCALL),
            "network event release");
    const auto eventMethod = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("network_event", d, f, asCALL_THISCALL), d);
    };
    eventMethod("network_event &opAssign(const network_event &in)", asMETHOD(NetworkEvent, assign));
    eventMethod("int get_type() const property", asMETHOD(NetworkEvent, getType));
    eventMethod("uint get_peer_id() const property", asMETHOD(NetworkEvent, getPeer));
    eventMethod("int get_channel() const property", asMETHOD(NetworkEvent, getChannel));
    eventMethod("string get_message() const property", asMETHOD(NetworkEvent, getMessage));
    checked(e->RegisterObjectType("network", 0, asOBJ_REF), "network");
    checked(e->RegisterObjectBehaviour("network", asBEHAVE_FACTORY, "network@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "network factory");
    checked(e->RegisterObjectBehaviour("network", asBEHAVE_ADDREF, "void f()", asMETHOD(Network, addRef),
                                       asCALL_THISCALL),
            "network addref");
    checked(e->RegisterObjectBehaviour("network", asBEHAVE_RELEASE, "void f()", asMETHOD(Network, release),
                                       asCALL_THISCALL),
            "network release");
    const auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("network", d, f, asCALL_THISCALL), d);
    };
    method("bool setup_server(int,int,int) const", asMETHOD(Network, setupServer));
    method("bool setup_client(int,int) const", asMETHOD(Network, setupClient));
    method("uint connect(const string &in,int) const", asMETHOD(Network, connect));
    method("bool send_reliable(uint,const string &in,int) const", asMETHOD(Network, reliable));
    method("bool send_unreliable(uint,const string &in,int) const", asMETHOD(Network, unreliable));
    method("network_event@ request() const", asMETHOD(Network, request));
    method("double get_peer_average_round_trip_time(uint) const", asMETHOD(Network, roundTrip));
    method("uint[]@ get_peer_list() const", asMETHOD(Network, peerList));
    method("string get_peer_address(uint) const", asMETHOD(Network, address));
    method("bool set_bandwidth_limits(double,double) const", asMETHOD(Network, bandwidth));
    method("bool disconnect_peer_softly(uint) const", asMETHOD(Network, softly));
    method("bool disconnect_peer(uint) const", asMETHOD(Network, disconnect));
    method("bool disconnect_peer_forcefully(uint) const", asMETHOD(Network, forceDisconnect));
    method("bool destroy() const", asMETHOD(Network, destroy));
    method("int get_connected_peers() const property", asMETHOD(Network, connected));
    method("double get_bytes_sent() const property", asMETHOD(Network, sent));
    method("double get_bytes_received() const property", asMETHOD(Network, received));
}
} // namespace bgt
