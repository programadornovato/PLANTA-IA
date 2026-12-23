#ifndef __PLANT_LOGIC_H__
#define __PLANT_LOGIC_H__

// PLANTA IA: decisiones de riego. No usa nada del ESP32, asi se puede probar en la PC.

#include <algorithm>
#include <cstdint>

// Convierte la lectura del ADC a porcentaje. Seco = numero alto, mojado = numero bajo.
inline int PlantPercent(int raw, int dry_raw, int wet_raw) {
    if (dry_raw == wet_raw) return 0;
    long pct = (long)(raw - dry_raw) * 100 / (wet_raw - dry_raw);
    return (int)std::clamp(pct, 0L, 100L);
}

// Calibracion automatica: parte de los valores de fabrica y aprende con el uso.
//  - 3 lecturas seguidas mas mojadas (o mas secas) que lo conocido amplian la escala.
//    Se toma la menos extrema de las 3, asi un pico de ruido no la mueve.
//  - Si la tierra ya se mojo pero su lectura no baja mas (tierra poco conductora o sonda
//    gastada), ese punto pasa a ser el 100%. Solo a la segunda vez que se traba: la primera
//    pide revisar el vaso, porque un vaso vacio se ve igual.
class AutoCalibrator {
public:
    static constexpr int kReadings = 3;
    static constexpr int kMargin = 50;      // cambios menores no cuentan
    static constexpr int kMinSpan = 600;    // distancia minima entre seco y mojado
    static constexpr int kMinWet = 300;     // mas bajo no es tierra: sonda en corto

    // Llamar con cada lectura valida. Devuelve true si cambio dry o wet.
    bool Observe(int raw, int& dry, int& wet) {
        if (raw < wet - kMargin && raw >= kMinWet) {
            wet_edge_ = wet_count_ == 0 ? raw : std::max(wet_edge_, raw);
            wet_count_++;
        } else {
            wet_count_ = 0;
        }
        if (raw > dry + kMargin) {
            dry_edge_ = dry_count_ == 0 ? raw : std::min(dry_edge_, raw);
            dry_count_++;
        } else {
            dry_count_ = 0;
        }
        if (wet_count_ >= kReadings) {
            wet = wet_edge_;
            wet_count_ = 0;
            return true;
        }
        if (dry_count_ >= kReadings) {
            dry = dry_edge_;
            dry_count_ = 0;
            return true;
        }
        return false;
    }

    void OnThirsty(int raw) {
        start_raw_ = raw;
        stuck_ = 0;
    }

    // Se trabo el riego. Devuelve true si la tierra ya estaba mojada y se ajusto wet.
    bool OnStuck(int raw, int dry, int& wet) {
        stuck_++;
        if (stuck_ < 2 || start_raw_ - raw < kMinSpan || dry - raw < kMinSpan) return false;
        wet = raw;
        return true;
    }

private:
    int wet_count_ = 0;
    int wet_edge_ = 0;
    int dry_count_ = 0;
    int dry_edge_ = 0;
    int start_raw_ = 0;
    int stuck_ = 0;
};

enum class PlantAction { None, Water, ScoldThirsty, ScoldNoWater };

// Reglas:
//  - 3 lecturas secas seguidas = tiene sed: primero regana, luego se riega.
//  - Despues de regar espera a que el agua baje y vuelve a medir.
//  - 3 riegos sin que suba la humedad = algo anda mal (vaso vacio, manguera o sonda
//    fuera de la tierra). Deja de regar para no inundar y pide ayuda.
//  - Se desbloquea sola cuando la tierra vuelve a estar humeda, o al llamar a Reset().
class PlantLogic {
public:
    static constexpr int kDryReadings = 3;
    static constexpr int kMaxTries = 3;
    static constexpr int kMinRise = 5;                       // puntos de % que deben subir
    static constexpr int kHysteresis = 10;                   // puntos sobre el limite = ya no tiene sed
    static constexpr uint32_t kSoakMs = 90 * 1000;           // espera despues de cada riego
    static constexpr uint32_t kScoldEveryMs = 30 * 60 * 1000;

    bool thirsty() const { return thirsty_; }
    bool blocked() const { return blocked_; }

    void Reset() {
        tries_ = 0;
        blocked_ = false;
    }

    // Avisa que la bomba se encendio (riego automatico o pedido por voz)
    void OnWatered(uint32_t now) {
        watered_ = true;
        watered_ms_ = now;
    }

    // Llamar con cada lectura valida. Devuelve lo que hay que hacer.
    PlantAction Update(int pct, int threshold, bool auto_water, uint32_t now) {
        if (pct >= std::min(threshold + kHysteresis, 100)) {  // ya esta contenta
            thirsty_ = false;
            dry_count_ = 0;
            scolded_ = false;
            Reset();
            return PlantAction::None;
        }
        if (pct < threshold) {
            if (dry_count_ < kDryReadings) dry_count_++;
        } else {
            dry_count_ = 0;
        }
        if (dry_count_ >= kDryReadings && !thirsty_) {
            thirsty_ = true;
            start_pct_ = pct;
        }
        if (!thirsty_) return PlantAction::None;

        bool soaking = watered_ && (now - watered_ms_) < kSoakMs;
        if (soaking) return PlantAction::None;

        if (!scolded_ || (now - scold_ms_) >= kScoldEveryMs) {
            scolded_ = true;
            scold_ms_ = now;
            return blocked_ ? PlantAction::ScoldNoWater : PlantAction::ScoldThirsty;
        }
        if (!auto_water || blocked_ || pct >= threshold) return PlantAction::None;

        if (tries_ > 0 && pct >= start_pct_ + kMinRise) {  // si esta subiendo: seguir
            tries_ = 0;
            start_pct_ = pct;
        }
        if (tries_ >= kMaxTries) {
            blocked_ = true;
            scold_ms_ = now;
            return PlantAction::ScoldNoWater;
        }
        if (tries_ == 0) start_pct_ = pct;
        tries_++;
        return PlantAction::Water;
    }

private:
    int dry_count_ = 0;
    int tries_ = 0;
    int start_pct_ = 0;
    bool thirsty_ = false;
    bool blocked_ = false;
    bool scolded_ = false;
    bool watered_ = false;
    uint32_t scold_ms_ = 0;
    uint32_t watered_ms_ = 0;
};

// Tope total de agua: evita inundar la maceta aunque la IA pida regar muchas veces.
class WaterBudget {
public:
    static constexpr int kMaxSeconds = 30;                  // segundos de bomba...
    static constexpr uint32_t kWindowMs = 10 * 60 * 1000;   // ...cada 10 minutos

    // Devuelve cuantos segundos se permiten de los pedidos (0 = hay que esperar)
    int Take(int seconds, uint32_t now) {
        if (!started_ || now - window_ms_ >= kWindowMs) {
            started_ = true;
            window_ms_ = now;
            used_ = 0;
        }
        int ok = std::clamp(kMaxSeconds - used_, 0, std::max(seconds, 0));
        used_ += ok;
        return ok;
    }

private:
    bool started_ = false;
    uint32_t window_ms_ = 0;
    int used_ = 0;
};

#endif  // __PLANT_LOGIC_H__
