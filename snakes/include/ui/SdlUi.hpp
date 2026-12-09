#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <SDL.h>
#include <SDL_ttf.h>
#include "discovery/GameCatalog.hpp"
#include "model/GameModel.hpp"
#include "session/Session.hpp"

class SdlUi {
public:
    struct Key {
        enum class Type { None, Char, Up, Down, Left, Right, Enter, TogglePathViz };
        Type type = Type::None;
        char ch = 0;
    };

    SdlUi();
    ~SdlUi();

    SdlUi(const SdlUi&) = delete;
    SdlUi& operator=(const SdlUi&) = delete;

    bool eof() const { return closed_; }
    int inputFd() const { return -1; }

    Key readKey();
    std::string prompt(const std::string& question, const std::string& defaultValue);

    void showMenu(const std::string& playerName, const std::string& notice);
    void showLobby(const std::vector<GameEntry>& games, bool asPlayer, size_t selectedIdx, const std::string& notice);
    void showGame(const GameView& view);

    bool pathVizActive() const { return pathVizActive_; }
    void setPathVizActive(bool v) { pathVizActive_ = v; }

private:
    struct CachedText {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
    };

    void beginFrame();
    void endFrame();
    void drawText(int x, int y, const std::string& text, SDL_Color color);

    SDL_Window* win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    TTF_Font* font_ = nullptr;
    std::unordered_map<std::string, CachedText> textCache_;
    bool closed_ = false;
    bool pathVizActive_ = false;
};
