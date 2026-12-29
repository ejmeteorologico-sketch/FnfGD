#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <fmt/format.h>
#include "chart.hpp"

using namespace geode::prelude;

namespace {

int tierOf(GJGameLevel* level) {
    if (level->m_demon.value() != 0) {
        switch (level->m_demonDifficulty) {
            case 3: return 5;   // easy demon
            case 4: return 6;   // medium demon
            case 5: return 8;   // insane demon
            case 6: return 9;   // extreme demon
            default: return 7;  // hard demon
        }
    }
    int stars = level->m_stars.value();
    if (stars >= 8) return 4;
    if (stars >= 6) return 3;
    if (stars >= 4) return 2;
    if (stars == 3) return 1;
    if (stars > 0) return 0;
    // sin estrellas: segun los votos de dificultad
    return std::clamp(level->getAverageDifficulty() - 1, 0, 4);
}

std::string songPath(GJGameLevel* level) {
    if (level->m_songID > 0)
        return MusicDownloadManager::sharedState()->pathForSong(level->m_songID);
    return LevelTools::getAudioFileName(level->m_audioTrack);
}

// Lee la cancion completa como audio mono
std::vector<float> decode(std::string path, int& rate) {
    std::vector<float> mono;
    std::string full = CCFileUtils::get()->fullPathForFilename(path.c_str(), false);
#ifdef GEODE_IS_ANDROID
    if (full.rfind("assets/", 0) == 0) full = "file:///android_asset/" + full.substr(7);
#endif
    auto system = FMODAudioEngine::get()->m_system;
    FMOD::Sound* sound = nullptr;
    if (system->createSound(full.c_str(), FMOD_CREATESAMPLE | FMOD_ACCURATETIME, nullptr, &sound) != FMOD_OK)
        return mono;
    FMOD_SOUND_FORMAT format;
    int channels = 0, bits = 0;
    float freq = 0.f;
    unsigned int bytes = 0, len1 = 0, len2 = 0;
    void *data1 = nullptr, *data2 = nullptr;
    sound->getFormat(nullptr, &format, &channels, &bits);
    sound->getDefaults(&freq, nullptr);
    sound->getLength(&bytes, FMOD_TIMEUNIT_PCMBYTES);
    rate = static_cast<int>(freq);
    bool pcm16 = format == FMOD_SOUND_FORMAT_PCM16;
    bool pcmFloat = format == FMOD_SOUND_FORMAT_PCMFLOAT;
    if ((pcm16 || pcmFloat) && channels > 0 && rate > 0
        && sound->lock(0, bytes, &data1, &data2, &len1, &len2) == FMOD_OK) {
        size_t frames = len1 / ((pcm16 ? 2 : 4) * channels);
        mono.resize(frames);
        for (size_t i = 0; i < frames; i++) {
            mono[i] = pcm16
                ? static_cast<short*>(data1)[i * channels] / 32768.f
                : static_cast<float*>(data1)[i * channels];
        }
        sound->unlock(data1, data2, len1, len2);
    }
    sound->release();
    return mono;
}

ccColor4F const COLORS[4] = {
    {0.75f, 0.35f, 0.95f, 1.f}, {0.2f, 0.8f, 1.f, 1.f},
    {0.25f, 0.9f, 0.35f, 1.f}, {1.f, 0.3f, 0.3f, 1.f},
};

// direccion: 0 izquierda, 1 abajo, 2 arriba, 3 derecha
CCDrawNode* makeArrow(int lane, ccColor4F fill) {
    CCPoint base[7] = {{-20, 0}, {0, 19}, {0, 8}, {18, 8}, {18, -8}, {0, -8}, {0, -19}};
    float angle = lane == 1 ? 1.5708f : lane == 2 ? -1.5708f : lane == 3 ? 3.14159f : 0.f;
    CCPoint p[7];
    for (int i = 0; i < 7; i++) p[i] = ccpRotateByAngle(base[i], ccp(0, 0), angle);
    auto node = CCDrawNode::create();
    // la punta y la cola se dibujan por separado (poligonos convexos)
    CCPoint head[3] = {p[0], p[1], p[6]};
    CCPoint tail[4] = {p[2], p[3], p[4], p[5]};
    node->drawPolygon(head, 3, fill, 0.f, fill);
    node->drawPolygon(tail, 4, fill, 0.f, fill);
    return node;
}

// Personajes propios del mod: figuras con ojos
CCDrawNode* makeFighter(int sides, ccColor4F fill) {
    auto node = CCDrawNode::create();
    std::vector<CCPoint> pts;
    for (int i = 0; i < sides; i++) {
        float a = 6.28318f * i / sides + 3.14159f / sides;
        pts.push_back({std::cos(a) * 36.f, std::sin(a) * 36.f});
    }
    node->drawPolygon(pts.data(), sides, fill, 2.f, {1.f, 1.f, 1.f, 1.f});
    for (float x : {-10.f, 10.f}) {
        node->drawDot({x, 6.f}, 6.f, {1.f, 1.f, 1.f, 1.f});
        node->drawDot({x, 5.f}, 3.f, {0.f, 0.f, 0.f, 1.f});
    }
    return node;
}

class DuelLayer : public CCLayerColor {
    Ref<PauseLayer> m_pause;
    chart::Tier m_tier;
    std::vector<chart::Note> m_notes;
    std::vector<CCDrawNode*> m_sprites;
    std::string m_path;
    CCDrawNode* m_me = nullptr;
    CCDrawNode* m_rival = nullptr;
    CCDrawNode* m_bar = nullptr;
    CCLabelBMFont* m_info = nullptr;
    CCLabelBMFont* m_judge = nullptr;
    float m_time = -2.f, m_length = 0.f, m_health = 0.5f;
    int m_score = 0, m_combo = 0, m_hits = 0, m_misses = 0;
    bool m_playing = false, m_over = false;

    float laneX(int lane) {
        // cada flecha en el centro de su zona tactil
        return CCDirector::get()->getWinSize().width * (lane + 0.5f) / 4.f;
    }
    static constexpr float TARGET = 55.f;

    CCLabelBMFont* text(char const* str, float scale, CCPoint pos) {
        auto label = CCLabelBMFont::create(str, "bigFont.fnt");
        label->setScale(scale);
        label->setPosition(pos);
        this->addChild(label, 5);
        return label;
    }

    bool setup(PauseLayer* pause, GJGameLevel* level) {
        if (!CCLayerColor::initWithColor({20, 10, 35, 255})) return false;
        m_pause = pause;
        int index = tierOf(level);
        m_tier = chart::TIERS[index];
        m_tier.window *= 1.35f;  // margen extra para pantallas tactiles
        m_path = songPath(level);

        auto engine = FMODAudioEngine::get();
        engine->resumeAllAudio();
        engine->stopAllMusic(true);

        int rate = 0;
        auto audio = decode(m_path, rate);
        if (!audio.empty()) {
            m_length = audio.size() / static_cast<float>(rate);
            m_notes = chart::generate(audio, rate, m_tier);
        }
        if (m_notes.empty()) {
            if (m_length <= 0.f) m_length = 90.f;
            m_notes = chart::fallback(m_length, m_tier);
        }
        m_sprites.assign(m_notes.size(), nullptr);

        auto win = CCDirector::get()->getWinSize();
        for (int i = 0; i < 4; i++) {
            auto target = makeArrow(i, {0.45f, 0.45f, 0.55f, 1.f});
            target->setPosition({laneX(i), TARGET});
            this->addChild(target, 1);
        }
        float red = 0.3f + index * 0.07f;
        m_rival = makeFighter(3 + index % 6, {red, 0.2f, 0.8f - index * 0.07f, 1.f});
        m_rival->setPosition({win.width / 4, win.height * 0.62f});
        this->addChild(m_rival);
        m_me = makeFighter(4, {0.2f, 0.75f, 0.4f, 1.f});
        m_me->setPosition({win.width * 0.75f, win.height * 0.62f});
        this->addChild(m_me);

        text(m_tier.name, 0.35f, {win.width / 4, win.height * 0.62f + 55.f});
        text(m_tier.rival, 0.4f, {win.width / 4, win.height * 0.62f - 50.f});
        text("Tu", 0.4f, {win.width * 0.75f, win.height * 0.62f - 50.f});
        text("SALIR", 0.4f, {win.width - 40.f, win.height - 20.f});
        m_info = text("", 0.35f, {win.width / 2, win.height - 34.f});
        m_judge = text("Preparate!", 0.6f, {win.width / 2, win.height * 0.4f});
        m_bar = CCDrawNode::create();
        this->addChild(m_bar, 4);

        this->setTouchEnabled(true);
        this->setKeyboardEnabled(true);
        this->setKeypadEnabled(true);
        this->scheduleUpdate();
        return true;
    }

    void judge(char const* str) {
        m_judge->setString(str);
        m_judge->stopAllActions();
        m_judge->setScale(0.75f);
        m_judge->runAction(CCScaleTo::create(0.15f, 0.55f));
    }

    void bounce(CCNode* node) {
        node->stopAllActions();
        node->setScale(1.25f);
        node->runAction(CCScaleTo::create(0.15f, 1.f));
    }

    void miss() {
        m_misses++;
        m_combo = 0;
        m_health -= m_tier.damage;
        judge("Fallo");
        bounce(m_rival);
    }

    void hit(int lane) {
        if (m_over || m_time < 0.f) return;
        int best = -1;
        float bestDiff = m_tier.window;
        for (size_t i = 0; i < m_notes.size(); i++) {
            auto& n = m_notes[i];
            if (n.time > m_time + m_tier.window) break;
            float diff = std::abs(n.time - m_time);
            if (!n.done && n.lane == lane && diff <= bestDiff) {
                best = static_cast<int>(i);
                bestDiff = diff;
            }
        }
        if (best < 0) return;
        m_notes[best].done = true;
        if (m_sprites[best]) {
            m_sprites[best]->removeFromParent();
            m_sprites[best] = nullptr;
        }
        bool perfect = bestDiff < m_tier.window * 0.4f;
        m_score += perfect ? 350 : 150;
        m_combo++;
        m_hits++;
        m_health = std::min(1.f, m_health + 0.025f);
        judge(perfect ? "Perfecto!" : "Bien");
        bounce(m_me);
    }

    void finish(bool won) {
        m_over = true;
        FMODAudioEngine::get()->stopAllMusic(true);
        int total = m_hits + m_misses;
        auto result = fmt::format("{}\nPrecision {}%\nToca para salir",
            won ? "GANASTE!" : "PERDISTE", total ? m_hits * 100 / total : 0);
        m_judge->stopAllActions();
        m_judge->setScale(0.55f);
        m_judge->setAlignment(kCCTextAlignmentCenter);
        m_judge->setString(result.c_str());
    }

    void leave() {
        this->unscheduleUpdate();
        this->setTouchEnabled(false);
        this->setKeyboardEnabled(false);
        this->setKeypadEnabled(false);
        FMODAudioEngine::get()->stopAllMusic(true);
        Ref<PauseLayer> pause = m_pause;
        CCDirector::get()->popScene();
        // reinicia el nivel para recuperar su musica
        Loader::get()->queueInMainThread([pause] {
            Loader::get()->queueInMainThread([pause] {
                if (pause->getParent()) pause->onRestart(nullptr);
            });
        });
    }

    void update(float dt) override {
        if (m_over) return;
        auto engine = FMODAudioEngine::get();
        m_time += dt;
        if (!m_playing && m_time >= 0.f) {
            m_playing = true;
            m_time = 0.f;
            engine->playMusic(m_path, false, 0.f, 0);
            judge("YA!");
        } else if (m_playing) {
            float music = engine->getMusicTimeMS(0) / 1000.f;
            if (music > 0.f && std::abs(music - m_time) > 0.03f) m_time = music;
        }

        auto win = CCDirector::get()->getWinSize();
        for (size_t i = 0; i < m_notes.size(); i++) {
            auto& n = m_notes[i];
            if (n.done) continue;
            float y = TARGET + (n.time - m_time) * m_tier.speed;
            if (y > win.height + 30.f) break;
            if (m_time - n.time > m_tier.window) {
                n.done = true;
                if (m_sprites[i]) m_sprites[i]->removeFromParent();
                m_sprites[i] = nullptr;
                miss();
                continue;
            }
            if (!m_sprites[i]) {
                m_sprites[i] = makeArrow(n.lane, COLORS[n.lane]);
                this->addChild(m_sprites[i], 2);
            }
            m_sprites[i]->setPosition({laneX(n.lane), y});
        }

        m_info->setString(fmt::format("Puntos {}  Combo {}", m_score, m_combo).c_str());

        float x = win.width / 2 - 100.f, top = win.height - 12.f;
        float split = x + 200.f * (1.f - std::clamp(m_health, 0.f, 1.f));
        m_bar->clear();
        m_bar->drawSegment({x, top}, {x + 200.f, top}, 5.f, {0.9f, 0.2f, 0.3f, 1.f});
        m_bar->drawSegment({split, top}, {x + 200.f, top}, 5.f, {0.2f, 0.9f, 0.4f, 1.f});

        if (m_health <= 0.f) finish(false);
        else if (m_time > m_length + 0.5f) finish(true);
    }

    // Pantalla tactil / raton
    void registerWithTouchDispatcher() override {
        CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -500, true);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        auto pos = touch->getLocation();
        auto win = CCDirector::get()->getWinSize();
        if (m_over || (pos.x > win.width - 80.f && pos.y > win.height - 45.f)) {
            this->leave();
            return true;
        }
        // cada cuarto de la pantalla es una flecha
        this->hit(std::clamp(static_cast<int>(pos.x / (win.width / 4)), 0, 3));
        return true;
    }

    // Teclado: flechas o D F J K
    void keyDown(enumKeyCodes key, double) override {
        if (key == KEY_Escape) return this->leave();
        if (key == KEY_Left || key == KEY_ArrowLeft || key == KEY_D) this->hit(0);
        else if (key == KEY_Down || key == KEY_ArrowDown || key == KEY_F) this->hit(1);
        else if (key == KEY_Up || key == KEY_ArrowUp || key == KEY_J) this->hit(2);
        else if (key == KEY_Right || key == KEY_ArrowRight || key == KEY_K) this->hit(3);
    }

    void keyBackClicked() override { this->leave(); }

public:
    static DuelLayer* create(PauseLayer* pause, GJGameLevel* level) {
        auto layer = new DuelLayer();
        if (layer->setup(pause, level)) {
            layer->autorelease();
            return layer;
        }
        delete layer;
        return nullptr;
    }
};

}  // namespace

class $modify(DuelPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto win = CCDirector::get()->getWinSize();
        auto sprite = ButtonSprite::create("Duelo");
        sprite->setScale(0.6f);
        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(DuelPauseLayer::onDuel));
        auto menu = CCMenu::create();
        menu->addChild(button);
        menu->setPosition({win.width - 55.f, 25.f});
        this->addChild(menu, 100);
    }

    void onDuel(CCObject*) {
        auto pl = PlayLayer::get();
        if (!pl) return;
        auto layer = DuelLayer::create(this, pl->m_level);
        if (!layer) return;
        auto scene = CCScene::create();
        scene->addChild(layer);
        CCDirector::get()->pushScene(scene);
    }
};
