#include "ui/SdlUi.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include "common/Constants.hpp"
#include "model/PathFinder.hpp"

namespace {
constexpr int kWindowWidth = 1020;
constexpr int kWindowHeight = 750;
constexpr int kFontPointSize = 16;
constexpr int kFrameDelayMs = 16;
constexpr size_t kMaxTextCacheEntries = 512;

constexpr int kAsciiLimit = 128;
constexpr uint8_t kUtf8ContinuationMask = 0xC0;
constexpr uint8_t kUtf8ContinuationTag = 0x80;

constexpr int kRgbaRedShift = 24;
constexpr int kRgbaGreenShift = 16;
constexpr int kRgbaBlueShift = 8;

constexpr int kPageMarginX = 40;
constexpr int kPromptQuestionY = 60;
constexpr int kPromptInputY = 100;
constexpr int kPromptHintY = 150;
constexpr int kMenuTitleY = 40;
constexpr int kMenuPlayerY = 80;
constexpr int kMenuItemStartY = 130;
constexpr int kMenuRowStepY = 30;
constexpr int kMenuNoticeGapY = 20;
constexpr int kLobbyTitleY = 30;
constexpr int kLobbyListStartY = 70;
constexpr int kLobbyRowStepY = 28;
constexpr int kLobbyFooterY = 360;
constexpr int kLobbyNoticeY = 395;

constexpr int kBoardHeaderY = 20;
constexpr int kBoardOriginX = 30;
constexpr int kBoardOriginY = 60;
constexpr int kMaxBoardPx = 600;
constexpr int kMinCellPx = 5;
constexpr int kMinDrawableSizePx = 2;
constexpr int kCellInsetPx = 1;
constexpr int kPathDotScaleDivisor = 3;

constexpr int kPanelOffsetX = 25;
constexpr int kPlayerRowStepY = 24;
constexpr int kSelfSummaryGapY = 12;
constexpr int kSelfSummaryRowStepY = 28;
constexpr int kControlsOffsetY = 16;
constexpr int kNoticeOffsetY = 40;

constexpr SDL_Color kBgColor{24, 26, 30, 255};
constexpr SDL_Color kBoardBgColor{34, 38, 44, 255};
constexpr SDL_Color kBoardBorderColor{120, 130, 145, 255};
constexpr SDL_Color kFoodColor{240, 205, 60, 255};
constexpr SDL_Color kWhiteColor{235, 240, 245, 255};
constexpr SDL_Color kDimColor{165, 175, 190, 255};
constexpr SDL_Color kAccentGreen{120, 220, 140, 255};
constexpr SDL_Color kAccentCyan{120, 210, 240, 255};
constexpr SDL_Color kPathColor{90, 240, 255, 255};
constexpr SDL_Color kNoticeColor{240, 210, 90, 255};
constexpr SDL_Color kSelfHeadColor{120, 255, 140, 255};
constexpr SDL_Color kOtherHeadColor{255, 90, 90, 255};

constexpr std::array<SDL_Color, 6> kSnakePalette{{
    {80, 220, 120, 255},
    {80, 200, 235, 255},
    {215, 110, 225, 255},
    {90, 150, 255, 255},
    {150, 240, 140, 255},
    {140, 235, 255, 255},
}};

const char* roleName(NodeRole r) {
    switch (r) {
        case NodeRole::Master: return "MASTER";
        case NodeRole::Deputy: return "DEPUTY";
        default: return "NORMAL";
    }
}

SDL_Color snakeColor(int idx) {
    const int paletteSize = static_cast<int>(kSnakePalette.size());
    return kSnakePalette[static_cast<size_t>(idx % paletteSize)];
}

std::string cacheKey(const std::string& text, SDL_Color c) {
    uint32_t rgba = (static_cast<uint32_t>(c.r) << kRgbaRedShift) |
                    (static_cast<uint32_t>(c.g) << kRgbaGreenShift) |
                    (static_cast<uint32_t>(c.b) << kRgbaBlueShift) |
                    static_cast<uint32_t>(c.a);
    return std::to_string(rgba) + ":" + text;
}
}

SdlUi::SdlUi() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
    if (TTF_Init() != 0) {
        SDL_Quit();
        throw std::runtime_error(TTF_GetError());
    }
    win_ = SDL_CreateWindow("Network Snake v2", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                            kWindowWidth, kWindowHeight, SDL_WINDOW_SHOWN);
    ren_ = win_ ? SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    font_ = TTF_OpenFont("/System/Library/Fonts/Menlo.ttc", kFontPointSize);
    if (!font_) font_ = TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", kFontPointSize);
    if (!win_ || !ren_ || !font_) {
        if (font_) TTF_CloseFont(font_);
        if (ren_) SDL_DestroyRenderer(ren_);
        if (win_) SDL_DestroyWindow(win_);
        TTF_Quit();
        SDL_Quit();
        throw std::runtime_error("Failed to initialize SDL2 window or monospace font");
    }
}

SdlUi::~SdlUi() {
    for (auto& kv : textCache_) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    textCache_.clear();
    if (font_) TTF_CloseFont(font_);
    if (ren_) SDL_DestroyRenderer(ren_);
    if (win_) SDL_DestroyWindow(win_);
    TTF_Quit();
    SDL_Quit();
}

void SdlUi::beginFrame() {
    SDL_SetRenderDrawColor(ren_, kBgColor.r, kBgColor.g, kBgColor.b, kBgColor.a);
    SDL_RenderClear(ren_);
}

void SdlUi::endFrame() {
    SDL_RenderPresent(ren_);
}

void SdlUi::drawText(int x, int y, const std::string& text, SDL_Color color) {
    if (text.empty()) return;
    if (textCache_.size() > kMaxTextCacheEntries) {
        for (auto& kv : textCache_) {
            if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
        }
        textCache_.clear();
    }
    const std::string key = cacheKey(text, color);
    auto it = textCache_.find(key);
    if (it == textCache_.end()) {
        SDL_Surface* surf = TTF_RenderUTF8_Blended(font_, text.c_str(), color);
        if (!surf) return;
        SDL_Texture* tex = SDL_CreateTextureFromSurface(ren_, surf);
        CachedText entry{tex, surf->w, surf->h};
        SDL_FreeSurface(surf);
        if (!tex) return;
        it = textCache_.emplace(key, entry).first;
    }
    SDL_Rect dst{x, y, it->second.w, it->second.h};
    SDL_RenderCopy(ren_, it->second.tex, nullptr, &dst);
}

SdlUi::Key SdlUi::readKey() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) {
            closed_ = true;
            return {};
        }
        if (e.type == SDL_KEYDOWN) {
            switch (e.key.keysym.sym) {
                case SDLK_t: return {Key::Type::TogglePathViz, 0};
                case SDLK_UP: return {Key::Type::Up, 0};
                case SDLK_DOWN: return {Key::Type::Down, 0};
                case SDLK_LEFT: return {Key::Type::Left, 0};
                case SDLK_RIGHT: return {Key::Type::Right, 0};
                case SDLK_RETURN:
                case SDLK_KP_ENTER: return {Key::Type::Enter, 0};
                default: {
                    int code = e.key.keysym.sym;
                    if (code > 0 && code < kAsciiLimit) {
                        return {Key::Type::Char, static_cast<char>(code)};
                    }
                    break;
                }
            }
        }
    }
    return {};
}

std::string SdlUi::prompt(const std::string& question, const std::string& defaultValue) {
    std::string input;
    for (;;) {
        if (closed_) return defaultValue;
        beginFrame();
        drawText(kPageMarginX, kPromptQuestionY, question + " [" + defaultValue + "]", kWhiteColor);
        drawText(kPageMarginX, kPromptInputY, "> " + (input.empty() ? defaultValue : input), kAccentGreen);
        drawText(kPageMarginX, kPromptHintY, "Enter: confirm   Esc: default", kDimColor);
        endFrame();

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                closed_ = true;
                return defaultValue;
            }
            if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) {
                    return input.empty() ? defaultValue : input;
                }
                if (e.key.keysym.sym == SDLK_ESCAPE) return defaultValue;
                if (e.key.keysym.sym == SDLK_BACKSPACE) {
                    if (!input.empty()) {
                        // UTF-8 safe pop
                        while (!input.empty() &&
                               (static_cast<uint8_t>(input.back()) & kUtf8ContinuationMask) == kUtf8ContinuationTag) {
                            input.pop_back();
                        }
                        if (!input.empty()) input.pop_back();
                    }
                } else {
                    int code = e.key.keysym.sym;
                    if (code > 0 && code < kAsciiLimit) {
                        char ch = static_cast<char>(code);
                        if (ch >= 32) input.push_back(ch);
                    }
                }
            }
        }
        SDL_Delay(kFrameDelayMs);
    }
}

void SdlUi::showMenu(const std::string& playerName, const std::string& notice) {
    beginFrame();
    const char* items[] = {
        "[C] Create local game (become MASTER)",
        "[J] Join game lobby",
        "[S] Create game via course server",
        "[N] Change player name",
        "[Q] Quit",
    };
    drawText(kPageMarginX, kMenuTitleY, "NETWORK SNAKE v2", kAccentGreen);
    drawText(kPageMarginX, kMenuPlayerY, "Player: " + playerName, kWhiteColor);
    int y = kMenuItemStartY;
    for (const char* item : items) {
        drawText(kPageMarginX, y, item, kWhiteColor);
        y += kMenuRowStepY;
    }
    drawText(kPageMarginX, y + kMenuNoticeGapY, notice.empty() ? "Ready" : notice, kNoticeColor);
    endFrame();
}

void SdlUi::showLobby(const std::vector<GameEntry>& games, bool asPlayer, size_t selectedIdx,
                      const std::string& notice) {
    beginFrame();
    drawText(kPageMarginX, kLobbyTitleY,
             std::string("Game Lobby | Join mode: ") + (asPlayer ? "PLAYER" : "VIEWER"), kAccentCyan);
    int y = kLobbyListStartY;
    if (games.empty()) {
        drawText(kPageMarginX, y, "Scanning multicast and course server...", kDimColor);
    } else {
        size_t idx = 0;
        for (const GameEntry& g : games) {
            if (idx >= Limits::kMaxLobbyEntries) break;
            int playing = 0;
            for (const Player& p : g.players) {
                if (p.status == PlayerStatus::Playing) ++playing;
            }
            const bool selected = (idx == selectedIdx);
            std::string line = std::to_string(idx + 1) + ". " + g.name +
                               " (" + g.master.toString() + ") " + std::to_string(g.players.size()) + "/" +
                               std::to_string(Limits::kMaxParticipants) +
                               " players, playing=" + std::to_string(playing) +
                               "  config " + std::to_string(g.config.width) + "x" +
                               std::to_string(g.config.height);
            drawText(kPageMarginX, y, line, selected ? kAccentGreen : kWhiteColor);
            y += kLobbyRowStepY;
            ++idx;
        }
    }
    drawText(kPageMarginX, kLobbyFooterY, "[Up/Down + Enter] or [1..9] Join   [P] Switch PLAYER/VIEWER   [Q] Back",
             kDimColor);
    drawText(kPageMarginX, kLobbyNoticeY, notice, kNoticeColor);
    endFrame();
}

void SdlUi::showGame(const GameView& v) {
    beginFrame();
    const GameModel& m = *v.model;
    const Field f = m.field();
    const int w = f.width();
    const int h = f.height();

    constexpr int kPanelMinWidth = 340;
    constexpr int kBottomReserve = 70;
    const int maxBoardW = std::min(kMaxBoardPx, kWindowWidth - kBoardOriginX - kPanelOffsetX - kPanelMinWidth);
    const int maxBoardH = std::min(kMaxBoardPx, kWindowHeight - kBoardOriginY - kBottomReserve);
    const int cell = std::max(kMinCellPx, std::min(maxBoardW / std::max(1, w), maxBoardH / std::max(1, h)));
    const int boardW = cell * w;
    const int boardH = cell * h;

    drawText(kBoardOriginX, kBoardHeaderY,
             "Game: " + v.gameName + " | " + v.status + " | State #" + std::to_string(m.stateOrder()) +
                 " | Food: " + std::to_string(m.foods().size()) + "/" + std::to_string(m.foodTarget()),
             kWhiteColor);

    SDL_SetRenderDrawColor(ren_, kBoardBgColor.r, kBoardBgColor.g, kBoardBgColor.b, kBoardBgColor.a);
    SDL_Rect boardRect{kBoardOriginX, kBoardOriginY, boardW, boardH};
    SDL_RenderFillRect(ren_, &boardRect);

    SDL_SetRenderDrawColor(ren_, kFoodColor.r, kFoodColor.g, kFoodColor.b, kFoodColor.a);
    for (const Coord& c : m.foods()) {
        const Coord wc = f.wrap(c);
        SDL_Rect r{kBoardOriginX + wc.x * cell + kCellInsetPx, kBoardOriginY + wc.y * cell + kCellInsetPx,
                   std::max(kMinDrawableSizePx, cell - kCellInsetPx * 2),
                   std::max(kMinDrawableSizePx, cell - kCellInsetPx * 2)};
        SDL_RenderFillRect(ren_, &r);
    }

    auto colorIndex = [&](int playerId) {
        int i = 0;
        for (const Player& p : m.players()) {
            if (p.id == playerId) return i;
            ++i;
        }
        return 0;
    };

    for (const Snake& s : m.snakes()) {
        SDL_Color col = snakeColor(colorIndex(s.playerId()));
        bool head = true;
        for (const Coord& c : s.cells()) {
            const Coord wc = f.wrap(c);
            SDL_SetRenderDrawColor(ren_, col.r, col.g, col.b, col.a);
            int pad = head ? 0 : kCellInsetPx;
            SDL_Rect r{kBoardOriginX + wc.x * cell + pad, kBoardOriginY + wc.y * cell + pad,
                       std::max(kMinDrawableSizePx, cell - pad * 2), std::max(kMinDrawableSizePx, cell - pad * 2)};
            SDL_RenderFillRect(ren_, &r);
            head = false;
        }
    }

    if (pathVizActive_) {
        Coord targetFood{0, 0};
        bool hasTarget = false;
        const std::vector<Coord> route =
            PathFinder::computeShortestPathToFood(m, v.myId, targetFood, hasTarget);

        if (!hasTarget && !m.foods().empty()) {
            if (const Snake* meSnake = m.snakeOf(v.myId)) {
                if (!meSnake->cells().empty()) {
                    if (auto nf = PathFinder::findNearestFood(m, meSnake->head())) {
                        targetFood = *nf;
                        hasTarget = true;
                    }
                }
            }
            if (!hasTarget) {
                targetFood = f.wrap(m.foods().front());
                hasTarget = true;
            }
        }

        if (hasTarget) {
            SDL_SetRenderDrawColor(ren_, kWhiteColor.r, kWhiteColor.g, kWhiteColor.b, kWhiteColor.a);
            SDL_Rect targetBox{kBoardOriginX + targetFood.x * cell, kBoardOriginY + targetFood.y * cell, cell, cell};
            SDL_RenderDrawRect(ren_, &targetBox);
        }

        SDL_SetRenderDrawColor(ren_, kPathColor.r, kPathColor.g, kPathColor.b, kPathColor.a);
        for (const Coord& pc : route) {
            const Coord wpc = f.wrap(pc);
            int dotPad = std::max(kCellInsetPx, cell / kPathDotScaleDivisor);
            SDL_Rect dot{kBoardOriginX + wpc.x * cell + dotPad, kBoardOriginY + wpc.y * cell + dotPad,
                         std::max(kMinDrawableSizePx, cell - dotPad * 2),
                         std::max(kMinDrawableSizePx, cell - dotPad * 2)};
            SDL_RenderFillRect(ren_, &dot);
        }

        for (const Snake& s : m.snakes()) {
            if (s.cells().empty()) continue;
            const Coord hc = f.wrap(s.head());
            const SDL_Color hCol = (s.playerId() == v.myId) ? kSelfHeadColor : kOtherHeadColor;
            SDL_SetRenderDrawColor(ren_, hCol.r, hCol.g, hCol.b, hCol.a);
            SDL_Rect headBox{kBoardOriginX + hc.x * cell, kBoardOriginY + hc.y * cell, cell, cell};
            SDL_RenderDrawRect(ren_, &headBox);
        }
    }

    SDL_SetRenderDrawColor(ren_, kBoardBorderColor.r, kBoardBorderColor.g, kBoardBorderColor.b, kBoardBorderColor.a);
    SDL_RenderDrawRect(ren_, &boardRect);

    std::vector<Player> ranked = m.players();
    std::sort(ranked.begin(), ranked.end(), [](const Player& a, const Player& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.id < b.id;
    });

    const int panelX = kBoardOriginX + boardW + kPanelOffsetX;
    int py = kBoardOriginY;
    drawText(panelX, py, "Players (by score):", kWhiteColor);
    py += kLobbyRowStepY;
    for (const Player& p : ranked) {
        SDL_Color col = snakeColor(colorIndex(p.id));
        const char* statusTag = (p.status == PlayerStatus::Playing) ? "P" : "V";
        std::string line = std::string(p.id == v.myId ? "* " : "  ") + p.name +
                           " [" + roleName(p.role)[0] + "/" + statusTag +
                           (p.type == PlayerType::Robot ? "/B" : "") +
                           "] " + std::to_string(p.score);
        drawText(panelX, py, line, col);
        py += kPlayerRowStepY;
    }

    if (const Player* me = m.findPlayer(v.myId)) {
        py += kSelfSummaryGapY;
        const char* myStatus = (me->status == PlayerStatus::Playing) ? "P" : "V";
        drawText(panelX, py,
                 "Me: " + me->name + " id=" + std::to_string(me->id) +
                     " " + roleName(me->role) + "/" + myStatus +
                     " score=" + std::to_string(me->score),
                 kWhiteColor);
        py += kSelfSummaryRowStepY;
    }

    drawText(kBoardOriginX, kBoardOriginY + boardH + kControlsOffsetY,
             std::string("WASD/Arrows: steer | V: play/view | R: robot | X: leave | T: PATH [") +
                 (pathVizActive_ ? "ON" : "OFF") + "]",
             pathVizActive_ ? kPathColor : kDimColor);
    drawText(kBoardOriginX, kBoardOriginY + boardH + kNoticeOffsetY, v.notice, kNoticeColor);
    endFrame();
}
