#ifndef __PLANT_OLED_DISPLAY_H__
#define __PLANT_OLED_DISPLAY_H__

// PLANTA IA: muestra en la OLED la carita de la planta (plant_face.h) y su humedad.
// - Boca sincronizada con el nivel real del audio de la bocina.
// - Se oculta sola para mostrar textos importantes (WiFi, activacion, avisos).

#include "application.h"
#include "codecs/no_audio_codec.h"
#include "device_state.h"
#include "display/oled_display.h"
#include "plant_care.h"
#include "plant_face.h"

#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>

// Nivel de la voz que sale a la bocina (0-100). Lo escribe el codec, lo lee la carita.
inline std::atomic<int> g_plant_voice_level{0};

// Codec igual al original, pero que mide el volumen de lo que se reproduce
class VoiceLevelCodec : public NoAudioCodecSimplex {
public:
    using NoAudioCodecSimplex::NoAudioCodecSimplex;

protected:
    int Write(const int16_t* data, int samples) override {
        int peak = 0;
        for (int i = 0; i < samples; i += 4) {
            int v = std::abs((int)data[i]);
            if (v > peak) peak = v;
        }
        int level = std::min(100, peak * 100 / 9000);
        if (level > g_plant_voice_level.load()) g_plant_voice_level.store(level);
        return NoAudioCodec::Write(data, samples);
    }
};

class PlantOledDisplay : public OledDisplay {
private:
    static constexpr int W = PlantFace::W;
    static constexpr int H = PlantFace::H;

    PlantFace canvas_;
    uint8_t prev_[W * H];
    uint16_t* rgb_ = nullptr;
    lv_image_dsc_t dsc_ = {};
    lv_obj_t* face_ = nullptr;
    lv_timer_t* timer_ = nullptr;

    std::atomic<int> mood_{(int)PlantMood::Neutral};
    std::atomic<uint32_t> text_until_ms_{0};

    // Animacion
    uint32_t next_blink_ms_ = 0, blink_start_ms_ = 0;
    bool blinking_ = false;
    uint32_t next_look_ms_ = 0;
    float look_x_ = 0, look_y_ = 0, target_x_ = 0, target_y_ = 0;
    float mouth_level_ = 0;
    uint32_t frame_ = 0;
    bool was_visible_ = false;

    static uint32_t NowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }
    static int Rand(int lo, int hi) { return lo + (int)(esp_random() % (uint32_t)(hi - lo + 1)); }

    void Present() {
        if (memcmp(canvas_.fb, prev_, sizeof(canvas_.fb)) == 0) return;
        memcpy(prev_, canvas_.fb, sizeof(canvas_.fb));
        for (int i = 0; i < W * H; i++) rgb_[i] = canvas_.fb[i] ? 0xFFFF : 0x0000;
        lv_obj_invalidate(face_);
    }

    bool FaceAllowed(DeviceState st) {
        if ((int32_t)(NowMs() - text_until_ms_.load()) < 0) return false;
        return st == kDeviceStateIdle || st == kDeviceStateConnecting ||
               st == kDeviceStateListening || st == kDeviceStateSpeaking;
    }

    static void TimerCb(lv_timer_t* t) {
        static_cast<PlantOledDisplay*>(lv_timer_get_user_data(t))->Tick();
    }

    void Tick() {
        DeviceState st = Application::GetInstance().GetDeviceState();
        if (!FaceAllowed(st)) {
            if (was_visible_) lv_obj_add_flag(face_, LV_OBJ_FLAG_HIDDEN);
            was_visible_ = false;
            return;
        }
        if (!was_visible_) {
            lv_obj_remove_flag(face_, LV_OBJ_FLAG_HIDDEN);
            memset(prev_, 2, sizeof(prev_));  // forzar redibujo
            was_visible_ = true;
        }
        lv_obj_move_foreground(face_);
        frame_++;
        uint32_t now = NowMs();
        PlantMood mood = (PlantMood)mood_.load();
        if (st == kDeviceStateIdle && mood != PlantMood::Sleepy) mood = PlantMood::Neutral;

        // ---- Mirada ----
        if ((int32_t)(now - next_look_ms_) >= 0) {
            if (st == kDeviceStateListening) {
                target_x_ = Rand(-1, 1); target_y_ = 0;
                next_look_ms_ = now + Rand(1500, 3000);
            } else if (st == kDeviceStateSpeaking) {
                target_x_ = Rand(-3, 3); target_y_ = Rand(-1, 1);
                next_look_ms_ = now + Rand(900, 2200);
            } else {
                if (Rand(0, 9) < 4) { target_x_ = 0; target_y_ = 0; }
                else { target_x_ = Rand(-5, 5); target_y_ = Rand(-2, 2); }
                next_look_ms_ = now + Rand(1500, 4500);
            }
            if (mood == PlantMood::Thinking) { target_x_ = 4; target_y_ = -3; }
            if (mood == PlantMood::Sad) target_y_ = 2;
        }
        look_x_ += (target_x_ - look_x_) * 0.35f;
        look_y_ += (target_y_ - look_y_) * 0.35f;

        // ---- Parpadeo ----
        if (!blinking_ && (int32_t)(now - next_blink_ms_) >= 0) {
            blinking_ = true;
            blink_start_ms_ = now;
        }
        float open = 1.0f;
        if (blinking_) {
            uint32_t dt = now - blink_start_ms_;
            if (dt < 80) open = 1.0f - dt / 80.0f;
            else if (dt < 160) open = (dt - 80) / 80.0f;
            else {
                blinking_ = false;
                next_blink_ms_ = now + Rand(2000, 5500);
                if (Rand(0, 5) == 0) next_blink_ms_ = now + 220;  // doble parpadeo
            }
        }

        // ---- Boca (volumen real de la voz) ----
        int lvl = g_plant_voice_level.load();
        g_plant_voice_level.store(std::max(0, lvl - 12));
        float target = (st == kDeviceStateSpeaking) ? lvl / 100.0f : 0.0f;
        mouth_level_ += (target - mouth_level_) * 0.6f;

        PlantFaceState s;
        s.mood = mood;
        s.open = open;
        s.look_x = look_x_;
        s.look_y = look_y_;
        s.mouth = mouth_level_;
        s.speaking = st == kDeviceStateSpeaking;
        s.humidity = g_plant_humidity;
        s.thirsty = g_plant_thirsty;
        s.pump = g_plant_pump;
        s.frame = frame_;
        canvas_.Render(s);
        Present();
    }

    static PlantMood MoodFromEmotion(const char* e) {
        if (!e) return PlantMood::Neutral;
        std::string s(e);
        auto is = [&](std::initializer_list<const char*> l) {
            for (auto x : l) if (s == x) return true;
            return false;
        };
        if (is({"happy", "laughing", "funny", "relaxed", "winking", "cool", "confident", "silly", "delicious"})) return PlantMood::Happy;
        if (is({"loving", "kissy", "embarrassed"})) return PlantMood::Love;
        if (is({"sad", "crying"})) return PlantMood::Sad;
        if (is({"surprised", "shocked", "amazed"})) return PlantMood::Surprised;
        if (is({"angry"})) return PlantMood::Angry;
        if (is({"sleepy"})) return PlantMood::Sleepy;
        if (is({"thinking", "confused"})) return PlantMood::Thinking;
        return PlantMood::Neutral;
    }

    void ShowTextFor(int ms) { text_until_ms_.store(NowMs() + ms); }

public:
    using OledDisplay::OledDisplay;

    void SetupUI() override {
        OledDisplay::SetupUI();
        DisplayLockGuard lock(this);

        rgb_ = (uint16_t*)heap_caps_calloc(W * H, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        if (!rgb_) rgb_ = (uint16_t*)calloc(W * H, sizeof(uint16_t));
        memset(prev_, 2, sizeof(prev_));

        dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
        dsc_.header.w = W;
        dsc_.header.h = H;
        dsc_.header.stride = W * 2;
        dsc_.data_size = W * H * 2;
        dsc_.data = (const uint8_t*)rgb_;

        face_ = lv_image_create(lv_screen_active());
        lv_image_set_src(face_, &dsc_);
        lv_obj_set_pos(face_, 0, 0);
        lv_obj_set_size(face_, W, H);
        lv_obj_add_flag(face_, LV_OBJ_FLAG_HIDDEN);

        next_blink_ms_ = NowMs() + 2000;
        timer_ = lv_timer_create(TimerCb, 40, this);
    }

    bool SetEmotion(const char* emotion) override {
        mood_.store((int)MoodFromEmotion(emotion));
        return OledDisplay::SetEmotion(emotion);
    }

    void SetChatMessage(const char* role, const char* content) override {
        if (role && content && strcmp(role, "system") == 0 && content[0] != '\0') {
            ShowTextFor(6000);
        }
        OledDisplay::SetChatMessage(role, content);
    }

    void ShowNotification(const char* notification, int duration_ms = 3000) override {
        ShowTextFor(duration_ms);
        OledDisplay::ShowNotification(notification, duration_ms);
    }

    void ShowNotification(const std::string& notification, int duration_ms = 3000) override {
        ShowTextFor(duration_ms);
        OledDisplay::ShowNotification(notification, duration_ms);
    }
};

#endif  // __PLANT_OLED_DISPLAY_H__
