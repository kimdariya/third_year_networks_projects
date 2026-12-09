#pragma once
#include <atomic>
#include <memory>
#include <string>
#include "app/AppSettings.hpp"
#include "common/Endpoint.hpp"
#include "discovery/GameCatalog.hpp"
#include "net/Messenger.hpp"
#include "net/MulticastListener.hpp"
#include "session/Session.hpp"
#include "ui/SdlUi.hpp"

class Application {
public:
    explicit Application(AppSettings settings);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int run();
    static void requestStop();

private:
    enum class Screen { Menu, Lobby, Game };

    bool ensureServerEndpoint();
    void pollMulticast(Millis now);
    void pollLobby(Millis now);
    void syncPathVizToSession();
    void tickMenu(Millis now);
    void tickLobby(Millis now);
    void tickGame(Millis now);
    void handleMenuKey(const SdlUi::Key& key);
    void handleLobbyKey(const SdlUi::Key& key);
    void handleGameKey(const SdlUi::Key& key);
    void changePlayerName();
    void createLocalGame();
    void createServerGame();
    void joinGame(const GameEntry& game);

    AppSettings settings_;
    Endpoint serverEp_;
    SdlUi ui_;
    MulticastListener multicast_;
    GameCatalog catalog_;
    std::unique_ptr<Messenger> lobbyNet_;
    Millis nextDiscoverAt_ = 0;
    size_t lobbySelected_ = 0;
    std::unique_ptr<Session> session_;
    Screen screen_ = Screen::Menu;
    std::string playerName_;
    std::string notice_;
    bool joinAsPlayer_ = true;
    bool pathVizEnabled_ = false;
    bool running_ = true;

    static std::atomic<bool> stopRequested_;
};
