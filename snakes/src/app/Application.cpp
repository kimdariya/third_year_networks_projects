#include "app/Application.hpp"
#include <algorithm>
#include <cctype>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <SDL.h>
#include "common/Clock.hpp"
#include "common/Constants.hpp"
#include "common/Logger.hpp"
#include "net/Protocol.hpp"
#include "net/Resolver.hpp"
#include "session/ClientSession.hpp"
#include "session/MasterSession.hpp"

namespace {
constexpr Millis kGameStepSleepMs = 15;

std::optional<int> parseStrictInt(const std::string& s) {
    if (s.empty()) return std::nullopt;
    try {
        size_t pos = 0;
        int v = std::stoi(s, &pos);
        if (pos != s.size()) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}
}

std::atomic<bool> Application::stopRequested_{false};

void Application::requestStop() {
    stopRequested_.store(true, std::memory_order_relaxed);//гарантирует атомарность только самой операции
}

Application::Application(AppSettings settings)
    : settings_(std::move(settings)),
      playerName_(settings_.playerName.empty() ? "Player" : settings_.playerName) {
    Logger::instance().init();
    ensureServerEndpoint();
    ui_.setPathVizActive(pathVizEnabled_);
}

Application::~Application() = default;

bool Application::ensureServerEndpoint() {
    if (serverEp_.valid()) return true;
    if (auto ip = Endpoint::parseIp(settings_.serverHost)) {
        serverEp_ = Endpoint(*ip, settings_.serverPort);
        return true;
    }
    if (auto ep = resolveIpv4(settings_.serverHost, settings_.serverPort)) {
        serverEp_ = *ep;
        return true;
    }
    return false;
}

void Application::pollMulticast(Millis now) {
    Endpoint from;
    snakes::v2::GameMessage msg;
    while (multicast_.receive(from, msg)) {
        for (GameEntry& e : ProtoMapper::entries(msg.announcement(), from)) {
            catalog_.update(std::move(e), now);
        }
    }
}

void Application::pollLobby(Millis now) {
    if (!lobbyNet_) {
        lobbyNet_ = std::make_unique<Messenger>();
        nextDiscoverAt_ = 0;
    }
    if (serverEp_.valid() && now >= nextDiscoverAt_) {
        lobbyNet_->send(serverEp_, MessageFactory::discover());
        nextDiscoverAt_ = now + Protocol::kDiscoverMs;
    }
    while (auto in = lobbyNet_->receive()) {
        if (in->msg.has_announcement()) {
            for (GameEntry& e : ProtoMapper::entries(in->msg.announcement(), in->from)) {
                catalog_.update(std::move(e), now);
            }
        }
    }
}

void Application::syncPathVizToSession() {
    ui_.setPathVizActive(pathVizEnabled_);
    if (!session_) return;
    if (auto* cs = dynamic_cast<ClientSession*>(session_.get())) {
        cs->setPathViz(pathVizEnabled_);
    } else if (auto* ms = dynamic_cast<MasterSession*>(session_.get())) {
        ms->setPathViz(pathVizEnabled_);
    }
}

int Application::run() {
    while (running_ && !stopRequested_.load(std::memory_order_relaxed) && !ui_.eof()) {
        const Millis now = Clock::now();
        pollMulticast(now);
        catalog_.expire(now);

        if (screen_ == Screen::Menu) {
            tickMenu(now);
        } else if (screen_ == Screen::Lobby) {
            tickLobby(now);
        } else if (screen_ == Screen::Game) {
            tickGame(now);
        }

        if (ui_.eof() || stopRequested_.load(std::memory_order_relaxed)) break;
        SDL_Delay(kGameStepSleepMs);
    }
    return 0;
}

void Application::tickMenu(Millis) {
    while (true) {
        SdlUi::Key key = ui_.readKey();
        if (key.type == SdlUi::Key::Type::None) break;
        handleMenuKey(key);
        if (!running_ || screen_ != Screen::Menu) break;
    }
    if (screen_ == Screen::Menu) {
        ui_.showMenu(playerName_, notice_);
    }
}

void Application::tickLobby(Millis now) {
    pollLobby(now);
    auto games = catalog_.list();
    if (!games.empty() && lobbySelected_ >= games.size()) {
        lobbySelected_ = games.size() - 1;
    }
    while (true) {
        SdlUi::Key key = ui_.readKey();
        if (key.type == SdlUi::Key::Type::None) break;
        handleLobbyKey(key);
        if (!running_ || screen_ != Screen::Lobby) break;
    }
    if (screen_ == Screen::Lobby) {
        games = catalog_.list();
        if (!games.empty() && lobbySelected_ >= games.size()) {
            lobbySelected_ = games.size() - 1;
        }
        ui_.showLobby(games, joinAsPlayer_, lobbySelected_, notice_);
    }
}

void Application::tickGame(Millis now) {
    while (true) {
        SdlUi::Key key = ui_.readKey();
        if (key.type == SdlUi::Key::Type::None) break;
        handleGameKey(key);
        if (!running_ || screen_ != Screen::Game) break;
    }
    if (!session_) {
        screen_ = Screen::Menu;
        return;
    }
    try {
        session_->tick(now);
        if (session_ && session_->shouldPromote()) {
            if (auto next = session_->successor()) {
                session_ = std::move(next);
                syncPathVizToSession();
            }
        }
    } catch (const std::exception& e) {
        Logger::instance().error(std::string("Session terminated with error: ") + e.what());
        notice_ = e.what();
        session_.reset();
        screen_ = Screen::Menu;
        return;
    }
    if (!session_ || session_->finished()) {
        notice_ = session_ && !session_->exitReason().empty() ? session_->exitReason() : "Session ended";
        session_.reset();
        screen_ = Screen::Menu;
        return;
    }
    syncPathVizToSession();
    ui_.showGame(session_->view());
}

void Application::handleMenuKey(const SdlUi::Key& key) {
    using T = SdlUi::Key::Type;
    if (key.type == T::TogglePathViz) {
        pathVizEnabled_ = !pathVizEnabled_;
        syncPathVizToSession();
        return;
    }
    if (key.type != T::Char) return;
    switch (std::tolower(static_cast<unsigned char>(key.ch))) {
        case 'c':
            createLocalGame();
            break;
        case 'j':
            notice_.clear();
            if (!ensureServerEndpoint()) {
                notice_ = "Course server DNS unresolved; showing local games";
            }
            lobbySelected_ = 0;
            screen_ = Screen::Lobby;
            nextDiscoverAt_ = 0;
            break;
        case 's':
            createServerGame();
            break;
        case 'n':
            changePlayerName();
            break;
        case 'q':
            running_ = false;
            break;
        default:
            break;
    }
}

void Application::handleLobbyKey(const SdlUi::Key& key) {
    using T = SdlUi::Key::Type;
    if (key.type == T::TogglePathViz) {
        pathVizEnabled_ = !pathVizEnabled_;
        syncPathVizToSession();
        return;
    }
    auto games = catalog_.list();
    if (key.type == T::Up) {
        if (lobbySelected_ > 0) --lobbySelected_;
        return;
    }
    if (key.type == T::Down) {
        if (!games.empty() && lobbySelected_ + 1 < games.size()) ++lobbySelected_;
        return;
    }
    if (key.type == T::Enter) {
        if (lobbySelected_ < games.size()) joinGame(games[lobbySelected_]);
        return;
    }
    if (key.type != T::Char) return;
    const char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key.ch)));
    if (ch == 'q') {
        lobbyNet_.reset();
        notice_.clear();
        screen_ = Screen::Menu;
        return;
    }
    if (ch == 'p') {
        joinAsPlayer_ = !joinAsPlayer_;
        return;
    }
    if (key.ch >= '1' && key.ch <= '9') {
        const size_t start =
            (lobbySelected_ >= Limits::kMaxLobbyEntries) ? (lobbySelected_ - Limits::kMaxLobbyEntries + 1) : 0;
        const size_t idx = start + static_cast<size_t>(key.ch - '1');
        if (idx < games.size()) {
            joinGame(games[idx]);
        }
    }
}

void Application::handleGameKey(const SdlUi::Key& key) {
    if (!session_) return;
    using T = SdlUi::Key::Type;
    switch (key.type) {
        case T::Up:
            session_->steer(Direction::Up);
            break;
        case T::Down:
            session_->steer(Direction::Down);
            break;
        case T::Left:
            session_->steer(Direction::Left);
            break;
        case T::Right:
            session_->steer(Direction::Right);
            break;
        case T::TogglePathViz:
            pathVizEnabled_ = !pathVizEnabled_;
            syncPathVizToSession();
            break;
        case T::Char: {
            const char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key.ch)));
            if (ch == 'w') {
                session_->steer(Direction::Up);
            } else if (ch == 's') {
                session_->steer(Direction::Down);
            } else if (ch == 'a') {
                session_->steer(Direction::Left);
            } else if (ch == 'd') {
                session_->steer(Direction::Right);
            } else if (ch == 'v') {
                session_->togglePlaying();
            } else if (ch == 'r') {
                ensureServerEndpoint();
                session_->inviteRobot(serverEp_);
            } else if (ch == 'x') {
                session_->leave();
            }
            break;
        }
        default:
            break;
    }
}

void Application::changePlayerName() {
    const std::string name = ui_.prompt("Player name (1..24 bytes)", playerName_);
    if (ui_.eof()) return;
    if (!ProtoMapper::validName(name, Limits::kMaxPlayerNameBytes)) {
        notice_ = "Invalid player name (must be 1..24 bytes)";
        return;
    }
    playerName_ = name;
    notice_ = "Player name set to " + playerName_;
}

void Application::createLocalGame() {
    const std::string gameName = ui_.prompt("Game name (1..32 bytes)", playerName_ + "'s game");
    if (ui_.eof()) return;
    if (!ProtoMapper::validName(gameName, Limits::kMaxGameNameBytes)) {
        notice_ = "Invalid game name (must be 1..32 bytes)";
        return;
    }

    GameConfig cfg;
    auto w = parseStrictInt(ui_.prompt("Field width (10..100)", std::to_string(cfg.width)));
    if (ui_.eof()) return;
    auto h = parseStrictInt(ui_.prompt("Field height (10..100)", std::to_string(cfg.height)));
    if (ui_.eof()) return;
    auto fs = parseStrictInt(ui_.prompt("Food static (0..10)", std::to_string(cfg.foodStatic)));
    if (ui_.eof()) return;
    auto delay = parseStrictInt(ui_.prompt("State delay ms (100..3000)", std::to_string(cfg.stateDelayMs)));
    if (ui_.eof()) return;

    if (!w || !h || !fs || !delay) {
        notice_ = "Invalid numeric game parameter";
        return;
    }
    cfg.width = *w;
    cfg.height = *h;
    cfg.foodStatic = *fs;
    cfg.stateDelayMs = *delay;
    if (!cfg.valid()) {
        notice_ = "Config out of range (10..100, food 0..10, delay 100..3000)";
        return;
    }

    lobbyNet_.reset();
    auto net = std::make_unique<Messenger>();
    session_ = std::make_unique<MasterSession>(std::move(net), gameName, cfg, playerName_);
    syncPathVizToSession();
    notice_.clear();
    screen_ = Screen::Game;
}

void Application::createServerGame() {
    if (!ensureServerEndpoint()) {
        notice_ = "Cannot resolve course server";
        return;
    }
    const std::string gameName = ui_.prompt("Server game name (1..32 bytes)", playerName_ + "'s game");
    if (ui_.eof()) return;
    if (!ProtoMapper::validName(gameName, Limits::kMaxGameNameBytes)) {
        notice_ = "Invalid game name (must be 1..32 bytes)";
        return;
    }
    lobbyNet_.reset();
    auto net = std::make_unique<Messenger>();
    session_ = std::make_unique<ClientSession>(std::move(net), serverEp_, playerName_, gameName,
                                               PlayerStatus::Playing, catalog_);
    syncPathVizToSession();
    notice_.clear();
    screen_ = Screen::Game;
}

void Application::joinGame(const GameEntry& game) {
    lobbyNet_.reset();
    auto net = std::make_unique<Messenger>();
    const PlayerStatus requested = joinAsPlayer_ ? PlayerStatus::Playing : PlayerStatus::Viewing;
    session_ = std::make_unique<ClientSession>(std::move(net), game, playerName_, requested, catalog_);
    syncPathVizToSession();
    notice_.clear();
    screen_ = Screen::Game;
}
