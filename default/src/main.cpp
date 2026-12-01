// Click Timing Trainer - a Geode mod for Geometry Dash.
//
// What it does (it never clicks for you):
//  * Remembers where you clicked on your furthest attempt of a level.
//  * On later attempts, every click shows how many blocks early or late it was
//    compared with that saved attempt.
//  * Optionally shows a countdown to your next saved click.
//
// By default it only runs on Slaughterhouse (level ID 27690100). You can change
// the ID or turn on "Use on any level" in the mod's settings.

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr double BLOCK = 30.0; // one block is 30 units

    struct State {
        bool active = false;
        int64_t levelID = 0;
        std::vector<double> reference; // click x positions from your furthest attempt, sorted
        std::vector<double> current;   // click x positions in this attempt
        size_t nextIdx = 0;            // next reference click still ahead of you
        double startX = 0.0;           // where this attempt started (0 or a practice checkpoint)
        double furthestX = 0.0;        // furthest x any recorded attempt reached
        bool showNext = true;
        bool freeze = false;
        double goodWindow = 0.5;
        double matchRange = 6.0;
        int lastNextTenths = -9999;
    };
    State g;

    const ccColor3B GREEN = ccc3(0x3f, 0xd0, 0x8a);
    const ccColor3B YELLOW = ccc3(0xf2, 0xa3, 0x3a);
    const ccColor3B RED = ccc3(0xff, 0x6b, 0x6b);
    const ccColor3B WHITE = ccc3(0xff, 0xff, 0xff);
    const ccColor3B GREY = ccc3(0xaa, 0xaa, 0xaa);

    std::string refKey() { return fmt::format("reference-{}", g.levelID); }
    std::string furthestKey() { return fmt::format("furthest-{}", g.levelID); }

    bool isTargetLevel(GJGameLevel* level) {
        if (!level) return false;
        auto mod = Mod::get();
        if (mod->getSettingValue<bool>("any-level")) return true;
        auto text = mod->getSettingValue<std::string>("level-id");
        try {
            return static_cast<long long>(level->m_levelID.value()) == std::stoll(text);
        } catch (...) {
            return false;
        }
    }

    void loadForLevel(GJGameLevel* level) {
        g.levelID = level->m_levelID.value();
        g.reference = Mod::get()->getSavedValue<std::vector<double>>(refKey());
        g.furthestX = Mod::get()->getSavedValue<double>(furthestKey());
        g.current.clear();
    }

    void saveReference() {
        Mod::get()->setSavedValue(refKey(), g.reference);
        Mod::get()->setSavedValue(furthestKey(), g.furthestX);
    }

    void resetNext() {
        g.nextIdx = std::lower_bound(g.reference.begin(), g.reference.end(), g.startX) - g.reference.begin();
        g.lastNextTenths = -9999;
    }

    // Called when an attempt ends (death or level complete).
    void finishAttempt(double endX) {
        if (g.current.empty()) return;
        if (g.freeze) return;
        if (endX < g.furthestX) return; // an earlier attempt got further, keep that one

        // Keep saved clicks from before this attempt started, replace the rest.
        std::vector<double> merged;
        for (auto x : g.reference) {
            if (x < g.startX) merged.push_back(x);
        }
        merged.insert(merged.end(), g.current.begin(), g.current.end());
        g.reference = std::move(merged);
        g.furthestX = endX;
        saveReference();
    }

    std::vector<double>::const_iterator nearestReference(double x) {
        auto first = g.reference.cbegin();
        auto last = g.reference.cend();
        auto it = std::lower_bound(first, last, x);
        if (it == first) return it;
        if (it == last) return std::prev(it);
        auto before = std::prev(it);
        return (x - *before <= *it - x) ? before : it;
    }

    void showLabel(PlayLayer* pl, std::string const& text, ccColor3B color) {
        auto label = typeinfo_cast<CCLabelBMFont*>(pl->getChildByID("click-label"_spr));
        if (!label) return;
        label->setString(text.c_str());
        label->setColor(color);
        label->stopAllActions();
        label->setOpacity(255);
        label->runAction(CCSequence::create(
            CCDelayTime::create(1.0f),
            CCFadeTo::create(0.4f, 0),
            nullptr
        ));
    }

    void onJump(PlayLayer* pl, double x) {
        g.current.push_back(x);
        auto n = g.current.size();
        double pct = pl->getCurrentPercent();

        if (g.reference.empty()) {
            showLabel(pl, fmt::format("Click {}  {:.1f}%  (no saved run yet)", n, pct), GREY);
            return;
        }

        auto it = nearestReference(x);
        double d = x - *it; // negative = you clicked before the saved spot (early)
        if (std::abs(d) > g.matchRange * BLOCK) {
            showLabel(pl, fmt::format("Click {}  {:.1f}%  (no saved click near here)", n, pct), GREY);
            return;
        }

        g.nextIdx = static_cast<size_t>(std::distance(g.reference.cbegin(), it)) + 1;
        g.lastNextTenths = -9999;

        double blocks = std::abs(d) / BLOCK;
        ccColor3B color = blocks <= g.goodWindow ? GREEN : (blocks <= g.goodWindow * 3.0 ? YELLOW : RED);
        if (blocks < 0.05) {
            showLabel(pl, fmt::format("Click {}  right on the mark", n), GREEN);
        } else {
            showLabel(pl, fmt::format("Click {}  {:.2f} blocks {}", n, blocks, d < 0 ? "early" : "late"), color);
        }
    }

    void updateNextLabel(PlayLayer* pl, double x) {
        if (!g.showNext) return;
        auto label = typeinfo_cast<CCLabelBMFont*>(pl->getChildByID("next-label"_spr));
        if (!label) return;

        while (g.nextIdx < g.reference.size() && g.reference[g.nextIdx] < x - 1.5 * BLOCK) {
            ++g.nextIdx;
        }

        if (g.nextIdx >= g.reference.size()) {
            if (g.lastNextTenths != -9998) {
                g.lastNextTenths = -9998;
                label->setString(g.reference.empty() ? "" : "No more saved clicks");
                label->setColor(GREY);
            }
            return;
        }

        double blocks = (g.reference[g.nextIdx] - x) / BLOCK;
        int tenths = static_cast<int>(std::lround(blocks * 10.0));
        if (tenths == g.lastNextTenths) return;
        g.lastNextTenths = tenths;

        if (blocks >= 0.0) {
            label->setString(fmt::format("Next click in {:.1f} blocks", blocks).c_str());
            label->setColor(blocks < 1.0 ? GREEN : WHITE);
        } else {
            label->setString(fmt::format("Saved click was {:.1f} blocks ago", -blocks).c_str());
            label->setColor(RED);
        }
    }
}

class $modify(ClickTimingPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();

        g.active = isTargetLevel(m_level);
        if (!g.active) return;

        auto mod = Mod::get();
        g.showNext = mod->getSettingValue<bool>("show-next-click");
        g.freeze = mod->getSettingValue<bool>("freeze-reference");
        g.goodWindow = mod->getSettingValue<double>("good-window");
        g.matchRange = mod->getSettingValue<double>("match-range");

        loadForLevel(m_level);
        g.startX = m_player1 ? m_player1->getPositionX() : 0.0;
        resetNext();

        auto win = CCDirector::get()->getWinSize();

        auto label = CCLabelBMFont::create("", "bigFont.fnt");
        label->setID("click-label"_spr);
        label->setScale(0.45f);
        label->setPosition({win.width / 2.f, win.height - 26.f});
        label->setOpacity(0);
        this->addChild(label, 100);

        if (g.showNext) {
            auto next = CCLabelBMFont::create("", "bigFont.fnt");
            next->setID("next-label"_spr);
            next->setScale(0.35f);
            next->setPosition({win.width / 2.f, win.height - 48.f});
            this->addChild(next, 100);
        }
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (!g.active || !m_player1) return;
        g.current.clear();
        g.startX = m_player1->getPositionX();
        resetNext();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (g.active && m_player1 && player == m_player1 && !m_player1->m_isDead) {
            finishAttempt(m_player1->getPositionX());
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        if (g.active && m_player1) {
            finishAttempt(m_player1->getPositionX());
        }
        PlayLayer::levelComplete();
    }
};

class $modify(ClickTimingBaseLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);

        // button 1 is the jump / click button
        if (!g.active || !down || button != 1 || !isPlayer1) return;
        auto pl = PlayLayer::get();
        if (!pl || !m_player1 || m_player1->m_isDead) return;
        onJump(pl, m_player1->getPositionX());
    }

    void update(float dt) {
        GJBaseGameLayer::update(dt);
        if (!g.active || !g.showNext) return;
        auto pl = PlayLayer::get();
        if (!pl || !m_player1) return;
        updateNextLabel(pl, m_player1->getPositionX());
    }
};
