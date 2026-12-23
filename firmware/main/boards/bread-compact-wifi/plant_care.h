#ifndef __PLANT_CARE_H__
#define __PLANT_CARE_H__

// PLANTA IA: sensor de humedad YL-69, bomba de agua, riego automatico y
// herramientas MCP (self.plant.*) para que la IA sepa como esta y pueda regarse.
//
// Seguridad de la bomba:
//  - Arranca apagada, y la resistencia de 10k la mantiene apagada durante el reinicio.
//  - Cada riego lo corta un temporizador aparte, aunque la tarea principal este ocupada.
//  - Hay un tope por riego (PLANT_MAX_WATER_SECONDS) y otro total (WaterBudget).

#include "application.h"
#include "config.h"
#include "device_state.h"
#include "mcp_server.h"
#include "plant_logic.h"
#include "settings.h"

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <mutex>
#include <string>

// Estado que lee la pantalla (humedad -1 = sensor sin senal)
inline std::atomic<int> g_plant_humidity{-1};
inline std::atomic<bool> g_plant_pump{false};
inline std::atomic<bool> g_plant_thirsty{false};

class PlantCare {
public:
    static void ForcePumpOff(gpio_num_t pin) {
        gpio_reset_pin(pin);
        gpio_pullup_dis(pin);  // gpio_reset_pin activa el pull-up: quitarlo enseguida
        gpio_set_level(pin, 0);
        gpio_set_direction(pin, GPIO_MODE_OUTPUT);
        gpio_set_level(pin, 0);
    }

    PlantCare(gpio_num_t adc_pin, gpio_num_t power_pin, gpio_num_t pump_pin)
        : power_pin_(power_pin), pump_pin_(pump_pin) {
        ForcePumpOff(pump_pin_);

        gpio_reset_pin(power_pin_);
        gpio_set_direction(power_pin_, GPIO_MODE_OUTPUT);
        gpio_set_level(power_pin_, 0);

        adc_unit_t unit;
        ESP_ERROR_CHECK(adc_oneshot_io_to_channel(adc_pin, &unit, &channel_));
        adc_oneshot_unit_init_cfg_t unit_cfg = {};
        unit_cfg.unit_id = unit;
        ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc_));
        adc_oneshot_chan_cfg_t chan_cfg = {};
        chan_cfg.atten = ADC_ATTEN_DB_12;
        chan_cfg.bitwidth = ADC_BITWIDTH_12;
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_, channel_, &chan_cfg));

        esp_timer_create_args_t timer_args = {};
        timer_args.callback = [](void* arg) { static_cast<PlantCare*>(arg)->StopPump(); };
        timer_args.arg = this;
        timer_args.name = "bomba_off";
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, &pump_timer_));

        {
            Settings s("planta");
            dry_raw_ = s.GetInt("seco", SOIL_DRY_RAW);
            wet_raw_ = s.GetInt("mojado", SOIL_WET_RAW);
            threshold_ = s.GetInt("limite", PLANT_THIRSTY_PCT);
            auto_water_ = s.GetBool("auto", true);
            scold_ = s.GetBool("regano", true);
        }

        RegisterTools();
        xTaskCreate([](void* arg) { static_cast<PlantCare*>(arg)->TaskLoop(); }, "plant_care", 6144,
                    this, 2, nullptr);
        ESP_LOGI(TAG, "Planta lista: AO=GPIO%d, VCC sensor=GPIO%d, bomba=GPIO%d", adc_pin, power_pin_,
                 pump_pin_);
    }

private:
    static constexpr const char* TAG = "PlantCare";
    static constexpr int kReadEveryMs = 15 * 1000;
    static constexpr int kMinSignal = 100;  // cuentas minimas al encender el modulo

    gpio_num_t power_pin_;
    gpio_num_t pump_pin_;
    adc_channel_t channel_;
    adc_oneshot_unit_handle_t adc_ = nullptr;
    esp_timer_handle_t pump_timer_ = nullptr;

    std::mutex sensor_mutex_;  // lecturas del ADC
    std::mutex pump_mutex_;    // bomba y tope de agua
    std::mutex logic_mutex_;   // reglas de riego
    PlantLogic logic_;
    WaterBudget budget_;
    AutoCalibrator auto_cal_;  // protegido por logic_mutex_

    std::atomic<int> raw_{-1};
    std::atomic<int> dry_raw_{SOIL_DRY_RAW};
    std::atomic<int> wet_raw_{SOIL_WET_RAW};
    std::atomic<int> threshold_{PLANT_THIRSTY_PCT};
    std::atomic<bool> auto_water_{true};
    std::atomic<bool> scold_{true};

    static uint32_t NowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

    // ---------------- Sensor ----------------

    int Sample(int n) {
        int sum = 0, ok = 0;
        for (int i = 0; i < n; i++) {
            int v = 0;
            if (adc_oneshot_read(adc_, channel_, &v) == ESP_OK) {
                sum += v;
                ok++;
            }
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        return ok ? sum / ok : 0;
    }

    // Enciende el modulo, mide y lo apaga. Devuelve -1 si el sensor no responde:
    // con el modulo conectado, AO sube al darle corriente; si no cambia, falta un cable.
    int ReadRaw() {
        std::lock_guard<std::mutex> lock(sensor_mutex_);
        int off = Sample(4);
        gpio_set_level(power_pin_, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
        int on = Sample(16);
        gpio_set_level(power_pin_, 0);
        int raw = (on - off < kMinSignal) ? -1 : on;
        raw_ = raw;
        g_plant_humidity = raw < 0 ? -1 : PlantPercent(raw, dry_raw_, wet_raw_);
        return raw;
    }

    // ---------------- Bomba ----------------

    // Devuelve los segundos que va a regar (0 = no se puede ahora)
    int StartPump(int seconds) {
        std::lock_guard<std::mutex> lock(pump_mutex_);
        if (g_plant_pump) return 0;
        seconds = budget_.Take(std::clamp(seconds, 1, PLANT_MAX_WATER_SECONDS), NowMs());
        if (seconds <= 0) return 0;
        // Primero el temporizador que la apaga; si falla, la bomba no se enciende
        if (esp_timer_start_once(pump_timer_, (uint64_t)seconds * 1000000) != ESP_OK) return 0;
        gpio_set_level(pump_pin_, 1);
        g_plant_pump = true;
        ESP_LOGI(TAG, "Bomba encendida %d s", seconds);
        return seconds;
    }

    void StopPump() {
        std::lock_guard<std::mutex> lock(pump_mutex_);
        gpio_set_level(pump_pin_, 0);
        esp_timer_stop(pump_timer_);
        if (g_plant_pump.exchange(false)) ESP_LOGI(TAG, "Bomba apagada");
    }

    // ---------------- Reganos ----------------

    // De 10 pm a 8 am no habla sola (si aun no tiene la hora de internet, tampoco)
    static bool IsDaytime() {
        time_t now = time(nullptr);
        struct tm t;
        localtime_r(&now, &t);
        return t.tm_year >= 125 && t.tm_hour >= 8 && t.tm_hour < 22;
    }

    // Inicia una conversacion como si alguien le hablara: la IA contesta con su propia voz
    void Say(const std::string& text) {
        ESP_LOGI(TAG, "Aviso: %s", text.c_str());
        auto& app = Application::GetInstance();
        if (!scold_ || !IsDaytime() || app.GetDeviceState() != kDeviceStateIdle) return;
        app.WakeWordInvoke(text);
    }

    void TaskLoop() {
        vTaskDelay(pdMS_TO_TICKS(5000));  // esperar a que la aplicacion arranque
        while (true) {
            if (!g_plant_pump) {  // la bomba mete ruido en la lectura
                int raw = ReadRaw();
                if (raw >= 0) {
                    Decide(raw);
                } else {
                    ESP_LOGW(TAG, "El sensor YL-69 no responde: revisa AO, VCC y GND");
                }
            }
            vTaskDelay(pdMS_TO_TICKS(kReadEveryMs));
        }
    }

    void Decide(int raw) {
        PlantAction action;
        int pct, dry, wet;
        bool learned;
        {
            std::lock_guard<std::mutex> lock(logic_mutex_);
            dry = dry_raw_;
            wet = wet_raw_;
            learned = auto_cal_.Observe(raw, dry, wet);
            pct = PlantPercent(raw, dry, wet);
            bool was_thirsty = logic_.thirsty();
            bool was_blocked = logic_.blocked();
            action = logic_.Update(pct, threshold_, auto_water_, NowMs());
            if (logic_.thirsty() && !was_thirsty) auto_cal_.OnThirsty(raw);
            if (logic_.blocked() && !was_blocked && auto_cal_.OnStuck(raw, dry, wet)) {
                learned = true;
                pct = PlantPercent(raw, dry, wet);
                action = logic_.Update(pct, threshold_, auto_water_, NowMs());
            }
            g_plant_thirsty = logic_.thirsty();
            g_plant_humidity = pct;
            if (learned) {
                dry_raw_ = dry;
                wet_raw_ = wet;
            }
        }
        if (learned) SaveCalibration(dry, wet);
        ESP_LOGI(TAG, "Humedad %d%% (lectura %d)", pct, raw_.load());
        switch (action) {
            case PlantAction::Water:
                Water(PLANT_WATER_SECONDS, false);
                break;
            case PlantAction::ScoldThirsty:
                Say("Aviso de tu sensor: tu tierra está al " + std::to_string(pct) +
                    " por ciento y tienes sed. Regáñame con humor por no cuidarte.");
                break;
            case PlantAction::ScoldNoWater:
                Say("Aviso de tu sensor: ya encendiste la bomba varias veces y tu tierra sigue seca. "
                    "Regáñame y pídeme revisar el vaso de agua, la manguera y la sonda.");
                break;
            case PlantAction::None:
                break;
        }
    }

    int Water(int seconds, bool by_user) {
        int real = StartPump(seconds);
        if (real > 0) {
            std::lock_guard<std::mutex> lock(logic_mutex_);
            if (by_user) logic_.Reset();
            logic_.OnWatered(NowMs());
        }
        return real;
    }

    // ---------------- Herramientas para la IA ----------------

    std::string StatusJson() {
        int h = g_plant_humidity;
        std::string state = h < 0                 ? "sensor_error"
                            : g_plant_thirsty     ? "thirsty"
                            : h < threshold_      ? "getting_dry"
                            : h > 85              ? "very_wet"
                                                  : "happy";
        bool blocked;
        {
            std::lock_guard<std::mutex> lock(logic_mutex_);
            blocked = logic_.blocked();
        }
        auto b = [](bool v) { return std::string(v ? "true" : "false"); };
        return "{\"humidity_percent\": " + (h < 0 ? std::string("null") : std::to_string(h)) +
               ", \"state\": \"" + state + "\", \"pump_on\": " + b(g_plant_pump) +
               ", \"auto_water\": " + b(auto_water_) + ", \"thirsty_below_percent\": " +
               std::to_string(threshold_.load()) + ", \"check_water_cup\": " + b(blocked) + "}";
    }

    void RegisterTools() {
        auto& mcp = McpServer::GetInstance();

        mcp.AddTool("self.plant.get_status",
            "You are a potted plant. Get your own current status: soil humidity (0 = dry, 100 = wet), "
            "whether you are thirsty, and whether the water pump is on. Call it before answering "
            "anything about how you feel, your soil, your thirst or watering. If check_water_cup is "
            "true, automatic watering stopped because humidity did not rise: ask the user to check "
            "the water cup, the hose and the probe.",
            PropertyList(), [this](const PropertyList&) -> ReturnValue { return StatusJson(); });

        mcp.AddTool("self.plant.water",
            "Turn on the water pump to water yourself for some seconds. It turns off by itself. "
            "Use it when the user asks to water you. 3 seconds is a normal amount.",
            PropertyList({Property("seconds", kPropertyTypeInteger, PLANT_WATER_SECONDS, 1,
                                   PLANT_MAX_WATER_SECONDS)}),
            [this](const PropertyList& p) -> ReturnValue {
                int real = Water(p["seconds"].value<int>(), true);
                if (real <= 0) {
                    return std::string("{\"watering\": false, \"reason\": \"pump already on, or water "
                                       "limit reached; wait about 10 minutes\"}");
                }
                return "{\"watering\": true, \"seconds\": " + std::to_string(real) + "}";
            });

        mcp.AddTool("self.plant.stop_water", "Turn off the water pump right now.", PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                StopPump();
                return true;
            });

        mcp.AddTool("self.plant.set_auto_water",
            "Turn automatic watering on or off. When on, you water yourself when your soil is dry.",
            PropertyList({Property("enabled", kPropertyTypeBoolean)}),
            [this](const PropertyList& p) -> ReturnValue {
                auto_water_ = p["enabled"].value<bool>();
                Settings("planta", true).SetBool("auto", auto_water_);
                return true;
            });

        mcp.AddTool("self.plant.set_scolding",
            "Turn on or off speaking first to scold the user when you are thirsty.",
            PropertyList({Property("enabled", kPropertyTypeBoolean)}),
            [this](const PropertyList& p) -> ReturnValue {
                scold_ = p["enabled"].value<bool>();
                Settings("planta", true).SetBool("regano", scold_);
                return true;
            });

        mcp.AddTool("self.plant.set_thirst_level",
            "Set the soil humidity percent below which you are thirsty. Around 30 suits most plants, "
            "15 suits cacti.",
            PropertyList({Property("percent", kPropertyTypeInteger, 5, 80)}),
            [this](const PropertyList& p) -> ReturnValue {
                threshold_ = p["percent"].value<int>();
                Settings("planta", true).SetInt("limite", threshold_);
                return true;
            });

        mcp.AddTool("self.plant.calibrate",
            "Optional manual calibration: the soil sensor already calibrates itself, so use this only "
            "if the user explicitly asks to calibrate by hand. It takes the current reading. Use point 'dry' when the user says "
            "the probe is clean and in the air, and 'wet' when its tips are in a glass of water. Tell "
            "the user to do that before you call it.",
            PropertyList({Property("point", kPropertyTypeString)}),
            [this](const PropertyList& p) -> ReturnValue {
                return Calibrate(p["point"].value<std::string>());
            });
    }

    void SaveCalibration(int dry, int wet) {
        ESP_LOGI(TAG, "Calibracion: seco=%d mojado=%d", dry, wet);
        Settings s("planta", true);
        s.SetInt("seco", dry);
        s.SetInt("mojado", wet);
    }

    std::string Calibrate(const std::string& point) {
        if (point != "dry" && point != "wet") return "{\"ok\": false, \"reason\": \"point must be dry or wet\"}";
        int raw = ReadRaw();
        std::lock_guard<std::mutex> lock(logic_mutex_);
        if (raw < 0) return "{\"ok\": false, \"reason\": \"sensor not responding, check the wires\"}";
        int dry = point == "dry" ? raw : dry_raw_.load();
        int wet = point == "wet" ? raw : wet_raw_.load();
        if (dry - wet < 300) {
            return "{\"ok\": false, \"reason\": \"dry and wet readings are too similar, check the probe "
                   "position\", \"reading\": " + std::to_string(raw) + "}";
        }
        dry_raw_ = dry;
        wet_raw_ = wet;
        SaveCalibration(dry, wet);
        g_plant_humidity = PlantPercent(raw, dry, wet);
        return "{\"ok\": true, \"reading\": " + std::to_string(raw) + "}";
    }
};

#endif  // __PLANT_CARE_H__
