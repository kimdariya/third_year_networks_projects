#include "net/Protocol.hpp"
#include <algorithm>
#include <cstdlib>
#include <set>
#include "common/Constants.hpp"

Direction ProtoMapper::direction(sn::Direction d) {
    switch (d) {
        case sn::UP: return Direction::Up;
        case sn::DOWN: return Direction::Down;
        case sn::LEFT: return Direction::Left;
        default: return Direction::Right;
    }
}
sn::Direction ProtoMapper::toProto(Direction d) {
    switch (d) {
        case Direction::Up: return sn::UP;
        case Direction::Down: return sn::DOWN;
        case Direction::Left: return sn::LEFT;
        default: return sn::RIGHT;
    }
}
NodeRole ProtoMapper::role(sn::NodeRole r) {
    switch (r) {
        case sn::MASTER: return NodeRole::Master;
        case sn::DEPUTY: return NodeRole::Deputy;
        default: return NodeRole::Normal;
    }
}
sn::NodeRole ProtoMapper::toProto(NodeRole r) {
    switch (r) {
        case NodeRole::Master: return sn::MASTER;
        case NodeRole::Deputy: return sn::DEPUTY;
        default: return sn::NORMAL;
    }
}
PlayerStatus ProtoMapper::status(sn::PlayerStatus s) {
    return s == sn::VIEWING ? PlayerStatus::Viewing : PlayerStatus::Playing;
}
sn::PlayerStatus ProtoMapper::toProto(PlayerStatus s) {
    return s == PlayerStatus::Viewing ? sn::VIEWING : sn::PLAYING;
}

std::optional<Direction> ProtoMapper::parseDirection(sn::Direction d) {
    if (!sn::Direction_IsValid(d)) return std::nullopt;
    return direction(d);
}
std::optional<NodeRole> ProtoMapper::parseRole(sn::NodeRole r) {
    if (!sn::NodeRole_IsValid(r)) return std::nullopt;
    return role(r);
}
std::optional<PlayerStatus> ProtoMapper::parseStatus(sn::PlayerStatus s) {
    if (!sn::PlayerStatus_IsValid(s)) return std::nullopt;
    return status(s);
}

bool ProtoMapper::validTopology(const std::vector<Player>& players) {
    int masters = 0, deputies = 0;
    for (const Player& p : players) {
        masters += p.role == NodeRole::Master;
        deputies += p.role == NodeRole::Deputy;
    }
    if (masters != 1 || players.empty()) return false;
    if (players.size() >= 2 && deputies != 1) return false;
    if (players.size() == 1 && deputies != 0) return false;
    return true;
}

void ProtoMapper::fill(sn::GameConfig* out, const GameConfig& c) {
    out->set_width(c.width);
    out->set_height(c.height);
    out->set_food_static(c.foodStatic);
    out->set_state_delay_ms(c.stateDelayMs);
}

void ProtoMapper::fill(sn::GamePlayers* out, const std::vector<Player>& players, int senderId) {
    for (const Player& p : players) {
        sn::GamePlayer* g = out->add_players();
        g->set_name(p.name);
        g->set_id(p.id);
        if (p.id != senderId && p.endpoint.valid()) {
            g->set_ip_address(p.endpoint.ipString());
            g->set_port(p.endpoint.port());
        }
        g->set_role(toProto(p.role));
        g->set_score(p.score);
        g->set_status(toProto(p.status));
        if (p.type == PlayerType::Robot) g->set_type(sn::ROBOT);
    }
}

void ProtoMapper::fill(sn::GameState::Snake* out, const Snake& snake, const Field& field) {
    out->set_player_id(snake.playerId());
    out->set_head_direction(toProto(snake.direction()));
    const auto& cells = snake.cells();
    sn::GameState::Coord* head = out->add_points();
    head->set_x(cells[0].x);
    head->set_y(cells[0].y);

    int dx = 0, dy = 0;
    auto flush = [&]() {
        if (dx == 0 && dy == 0) return;
        sn::GameState::Coord* off = out->add_points();
        if (dx != 0) off->set_x(dx);
        if (dy != 0) off->set_y(dy);
        dx = dy = 0;
    };
    for (size_t i = 1; i < cells.size(); ++i) {
        Coord u = field.unitBetween(cells[i - 1], cells[i]);
        bool sameSegment = (dx != 0 && u.x != 0 && (dx > 0) == (u.x > 0)) ||
                           (dy != 0 && u.y != 0 && (dy > 0) == (u.y > 0));
        if (!sameSegment) flush();
        dx += u.x;
        dy += u.y;
    }
    flush();
}

void ProtoMapper::fill(sn::GameState* out, const GameModel& model, int senderId) {
    out->set_state_order(model.stateOrder());
    out->set_next_player_id(model.nextPlayerId());
    const Field field = model.field();
    for (const Snake& s : model.snakes()) fill(out->add_snakes(), s, field);
    for (const Coord& f : model.foods()) {
        sn::GameState::Coord* c = out->add_foods();
        c->set_x(f.x);
        c->set_y(f.y);
    }
    fill(out->mutable_players(), model.players(), senderId);
}

std::optional<Snake> ProtoMapper::snake(const sn::GameState::Snake& in, const Field& field) {
    if (in.points_size() < 2 || in.player_id() <= 0) return std::nullopt;
    auto headDir = parseDirection(in.head_direction());
    if (!headDir) return std::nullopt;
    Coord pos{in.points(0).x(), in.points(0).y()};
    if (!field.contains(pos)) return std::nullopt;
    std::deque<Coord> cells{pos};
    std::set<Coord> seen{pos};
    for (int i = 1; i < in.points_size(); ++i) {
        int ox = in.points(i).x(), oy = in.points(i).y();
        if ((ox != 0) == (oy != 0)) return std::nullopt;
        int steps = std::abs(ox) + std::abs(oy);
        Coord u{(ox > 0) - (ox < 0), (oy > 0) - (oy < 0)};
        if (steps == 0 || steps > Limits::kMaxSnakeLength) return std::nullopt;
        for (int s = 0; s < steps; ++s) {
            pos = field.wrap({pos.x + u.x, pos.y + u.y});
            if (!seen.insert(pos).second) return std::nullopt;//проверка на самопересечение
            cells.push_back(pos);
            if (static_cast<int>(cells.size()) > Limits::kMaxSnakeLength) return std::nullopt;
        }
    }
    if (static_cast<int>(cells.size()) < Limits::kMinSnakeLength) return std::nullopt;
    return Snake(in.player_id(), std::move(cells), *headDir);
}

std::optional<std::vector<Player>> ProtoMapper::players(const sn::GamePlayers& in, const Endpoint& source) {
    if (in.players_size() > Limits::kMaxParticipants) return std::nullopt;
    std::vector<Player> result;
    std::set<int> ids;
    std::set<Endpoint> endpoints;
    int withoutAddress = 0;
    for (const sn::GamePlayer& g : in.players()) {
        auto r = parseRole(g.role());
        auto s = parseStatus(g.status());
        if (!validName(g.name(), Limits::kMaxPlayerNameBytes) || g.id() <= 0 || g.score() < 0) return std::nullopt;
        if (!r || !s || !ids.insert(g.id()).second) return std::nullopt;
        PlayerType type = PlayerType::Human;
        if (g.has_type()) {
            if (!sn::PlayerType_IsValid(g.type())) return std::nullopt;
            type = g.type() == sn::ROBOT ? PlayerType::Robot : PlayerType::Human;
        }
        Endpoint ep = source;
        if (g.has_ip_address() || g.has_port()) {
            auto ip = Endpoint::parseIp(g.ip_address());
            if (!g.has_ip_address() || !ip || !g.has_port() ||
                g.port() < Protocol::kMinPort || g.port() > Protocol::kMaxPort) {
                return std::nullopt;
            }
            ep = Endpoint(*ip, static_cast<uint16_t>(g.port()));
        } else {
            if (++withoutAddress > 1) return std::nullopt;
        }
        if (!endpoints.insert(ep).second) return std::nullopt;
        result.push_back(Player{g.name(), g.id(), ep, *r, *s, g.score(), type});
    }
    return result;
}

std::optional<StateSnapshot> ProtoMapper::snapshot(const sn::GameState& in, const GameConfig& config,
                                                   const Endpoint& source) {
    if (in.state_order() < 0 || in.next_player_id() <= 0) return std::nullopt;
    if (!config.valid()) return std::nullopt;
    auto ps = players(in.players(), source);
    if (!ps || !validTopology(*ps)) return std::nullopt;
    int playing = 0, maxId = 0;
    for (const Player& p : *ps) {
        playing += p.status == PlayerStatus::Playing;
        maxId = std::max(maxId, p.id);
    }
    if (in.next_player_id() <= maxId) return std::nullopt;
    if (in.snakes_size() > Limits::kMaxSnakes || in.snakes_size() != playing) return std::nullopt;

    const Field field(config.width, config.height);
    StateSnapshot snap;
    std::set<int> owners;
    for (const auto& s : in.snakes()) {
        auto sn = snake(s, field);
        if (!sn || !owners.insert(sn->playerId()).second) return std::nullopt;
        auto owner = std::find_if(ps->begin(), ps->end(), [&](const Player& p) { return p.id == sn->playerId(); });
        if (owner == ps->end() || owner->status != PlayerStatus::Playing) return std::nullopt;
        snap.snakes.push_back(std::move(*sn));
    }
    if (in.foods_size() > config.foodStatic + Limits::kMaxSnakes) return std::nullopt;
    std::set<Coord> occupied;
    for (const Snake& s : snap.snakes)
        for (const Coord& c : s.cells())
            if (!occupied.insert(c).second) return std::nullopt;
    for (const auto& f : in.foods()) {
        Coord c{f.x(), f.y()};
        if (!field.contains(c) || occupied.count(c)) return std::nullopt;
        if (!snap.foods.empty() && std::find(snap.foods.begin(), snap.foods.end(), c) != snap.foods.end())
            return std::nullopt;
        snap.foods.push_back(c);
    }
    snap.players = std::move(*ps);
    snap.stateOrder = in.state_order();
    snap.nextPlayerId = in.next_player_id();
    return snap;
}

std::vector<GameEntry> ProtoMapper::entries(const sn::GameMessage::AnnouncementMsg& in, const Endpoint& source) {
    std::vector<GameEntry> result;
    for (const sn::GameAnnouncement& g : in.games()) {
        GameConfig cfg;
        cfg.width = g.config().width();
        cfg.height = g.config().height();
        cfg.foodStatic = g.config().food_static();
        cfg.stateDelayMs = g.config().state_delay_ms();
        auto ps = players(g.players(), source);
        if (!cfg.valid() || !ps || !validTopology(*ps) || !validName(g.game_name(), Limits::kMaxGameNameBytes))
            continue;
        GameEntry e;
        e.name = g.game_name();
        e.master = source;
        for (const Player& p : *ps) {
            if (p.role == NodeRole::Master && p.endpoint.valid()) {
                e.master = p.endpoint;
                break;
            }
        }
        e.players = std::move(*ps);
        e.config = cfg;
        e.canJoin = g.can_join();
        result.push_back(std::move(e));
    }
    return result;
}

sn::GameMessage MessageFactory::ping() {
    sn::GameMessage m;
    m.mutable_ping();
    return m;
}
sn::GameMessage MessageFactory::steer(Direction d) {
    sn::GameMessage m;
    m.mutable_steer()->set_direction(ProtoMapper::toProto(d));
    return m;
}
sn::GameMessage MessageFactory::state(const GameModel& model, int senderId) {
    sn::GameMessage m;
    ProtoMapper::fill(m.mutable_state()->mutable_state(), model, senderId);
    return m;
}
sn::GameMessage MessageFactory::announcement(const GameModel& model, const std::string& gameName, int senderId) {
    sn::GameMessage m;
    sn::GameAnnouncement* g = m.mutable_announcement()->add_games();
    ProtoMapper::fill(g->mutable_players(), model.players(), senderId);
    ProtoMapper::fill(g->mutable_config(), model.config());
    g->set_can_join(model.canJoinAsPlayer());
    g->set_game_name(gameName);
    return m;
}
sn::GameMessage MessageFactory::discover() {
    sn::GameMessage m;
    m.mutable_discover();
    return m;
}
sn::GameMessage MessageFactory::join(const std::string& playerName, const std::string& gameName, PlayerStatus status) {
    sn::GameMessage m;
    sn::GameMessage::JoinMsg* j = m.mutable_join();
    j->set_player_name(playerName);
    j->set_game_name(gameName);
    j->set_requested_status(ProtoMapper::toProto(status));
    return m;
}
sn::GameMessage MessageFactory::statusChange(PlayerStatus status) {
    sn::GameMessage m;
    m.mutable_player_status_change()->set_status(ProtoMapper::toProto(status));
    return m;
}
sn::GameMessage MessageFactory::leave() {
    sn::GameMessage m;
    m.mutable_leave();
    return m;
}
sn::GameMessage MessageFactory::roleChange(std::optional<NodeRole> sender, std::optional<NodeRole> receiver, int stateOrder) {
    sn::GameMessage m;
    sn::GameMessage::NodeRoleChangeMsg* r = m.mutable_node_role_change();
    if (sender) r->set_sender_role(ProtoMapper::toProto(*sender));
    if (receiver) r->set_receiver_role(ProtoMapper::toProto(*receiver));
    r->set_state_order(stateOrder);
    return m;
}