#ifndef __PLANT_FACE_H__
#define __PLANT_FACE_H__

// PLANTA IA: dibuja la carita de la planta en 128x64 (1 = pixel encendido).
// No usa nada del ESP32, asi se puede probar en la PC.
//  - Dos hojas que se levantan con agua y se caen con sed.
//  - Ojos grandes con brillos, parpadeo y expresiones.
//  - Boca que se abre con el volumen real de la voz.
//  - Tanque a la derecha con el porcentaje de humedad de la tierra.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

enum class PlantMood { Neutral, Happy, Sad, Surprised, Angry, Sleepy, Thinking, Love };

struct PlantFaceState {
    PlantMood mood = PlantMood::Neutral;
    float open = 1;          // parpados: 0 cerrado .. 1 abierto
    float look_x = 0, look_y = 0;
    float mouth = 0;         // 0 .. 1, volumen de la voz
    bool speaking = false;
    int humidity = -1;       // 0..100, -1 = sensor sin senal
    bool thirsty = false;
    bool pump = false;
    uint32_t frame = 0;      // 25 cuadros por segundo
};

class PlantFace {
public:
    static constexpr int W = 128;
    static constexpr int H = 64;
    uint8_t fb[W * H] = {};

    void Render(const PlantFaceState& s) {
        memset(fb, 0, sizeof(fb));
        PlantMood mood = s.mood;
        if (s.thirsty && !s.pump && (mood == PlantMood::Neutral || mood == PlantMood::Happy))
            mood = PlantMood::Sad;
        if (s.pump) mood = PlantMood::Happy;

        // Hojas: 0 = caidas, 1 = paradas
        float up = s.humidity < 0 ? 0.6f : std::clamp(s.humidity / 55.0f, 0.0f, 1.0f);
        if (s.pump) up = std::max(up, 0.8f);
        up += 0.05f * sinf(s.frame * 0.08f);  // se mecen un poquito
        DrawSprout(up);

        float open = s.open;
        if (mood == PlantMood::Sleepy) open *= 0.35f;
        if (mood == PlantMood::Angry) open *= 0.7f;
        bool smile_eyes = s.pump || ((mood == PlantMood::Happy || mood == PlantMood::Love) && s.speaking);
        DrawEye(kCx - 20, -1, open, s, mood, smile_eyes);
        DrawEye(kCx + 20, +1, open, s, mood, smile_eyes);
        DrawMouth(s, mood);
        if (mood == PlantMood::Love || mood == PlantMood::Happy) {
            Cheek(kCx - 36);
            Cheek(kCx + 32);
        }
        if (s.thirsty && !s.pump) DrawSweat(s.frame);
        if (s.pump) DrawRain(s.frame);
        DrawTank(s);
    }

private:
    static constexpr int kCx = 46;     // centro de la cara
    static constexpr int kEyeY = 36;
    static constexpr int kMouthY = 54;

    void Px(int x, int y, uint8_t v) {
        if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = v;
    }
    static bool In(float x, float y, float cx, float cy, float rx, float ry) {
        float dx = (x - cx) / rx, dy = (y - cy) / ry;
        return dx * dx + dy * dy <= 1.0f;
    }
    void Ellipse(float cx, float cy, float rx, float ry, uint8_t v) {
        if (rx <= 0 || ry <= 0) return;
        for (int y = (int)(cy - ry - 1); y <= (int)(cy + ry + 1); y++)
            for (int x = (int)(cx - rx - 1); x <= (int)(cx + rx + 1); x++)
                if (In(x, y, cx, cy, rx, ry)) Px(x, y, v);
    }
    void Dot(float x, float y, float r, uint8_t v) {
        for (int yy = (int)floorf(y - r); yy <= (int)ceilf(y + r); yy++)
            for (int xx = (int)floorf(x - r); xx <= (int)ceilf(x + r); xx++) {
                float dx = xx - x, dy = yy - y;
                if (dx * dx + dy * dy <= r * r + 0.25f) Px(xx, yy, v);
            }
    }
    void Bezier(float x0, float y0, float x1, float y1, float x2, float y2, float r, uint8_t v = 1) {
        for (int i = 0; i <= 40; i++) {
            float t = i / 40.0f, u = 1 - t;
            Dot(u * u * x0 + 2 * u * t * x1 + t * t * x2, u * u * y0 + 2 * u * t * y1 + t * t * y2, r, v);
        }
    }

    // Hoja: una lente entre la base y la punta, con su nervio al centro
    void Leaf(float x0, float y0, float x1, float y1, float width) {
        float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
        float nx = -dy / len, ny = dx / len;
        for (int i = 0; i <= 60; i++) {
            float t = i / 60.0f, w = width * sinf((float)M_PI * powf(t, 0.8f));
            for (float k = -w; k <= w; k += 0.4f)
                Px((int)lroundf(x0 + dx * t + nx * k), (int)lroundf(y0 + dy * t + ny * k), 1);
        }
        for (int i = 8; i <= 46; i++) {
            float t = i / 60.0f;
            Px((int)lroundf(x0 + dx * t), (int)lroundf(y0 + dy * t), 0);
        }
    }

    void DrawSprout(float up) {
        const float bx = kCx, by = 15;
        Bezier(bx, 23, bx + 1, 19, bx, by, 0.9f);
        float a = (-14 + 52 * std::clamp(up, 0.0f, 1.05f)) * (float)M_PI / 180.0f;  // angulo de las hojas
        float lx = 20 * cosf(a), ly = 20 * sinf(a);
        Leaf(bx - 1, by, bx - 1 - lx, by - ly, 4.2f);
        Leaf(bx + 1, by, bx + 1 + lx, by - ly, 4.2f);
    }

    void DrawEye(int cx, int outer, float open, const PlantFaceState& s, PlantMood mood, bool smile) {
        const float cy = kEyeY, o = (float)outer;
        // Cejas solo cuando dicen algo
        if (mood == PlantMood::Sad)
            Bezier(cx + o * 10, cy - 9, cx + o * 2, cy - 12, cx - o * 6, cy - 14, 0.7f);
        if (mood == PlantMood::Angry)
            Bezier(cx + o * 10, cy - 14, cx + o * 2, cy - 11, cx - o * 7, cy - 7, 0.9f);
        if (mood == PlantMood::Thinking && outer > 0)
            Bezier(cx - 7, cy - 13, cx, cy - 16, cx + 8, cy - 13, 0.7f);

        if (smile) {  // ^ ^
            Bezier(cx - 9, cy + 3, cx, cy - 11, cx + 9, cy + 3, 1.2f);
            return;
        }
        float rx = 9, ry = (mood == PlantMood::Surprised ? 11.0f : 10.0f) * open;
        if (ry < 2) {
            Bezier(cx - 9, cy, cx, cy + 5, cx + 9, cy, 1.0f);
            return;
        }
        Ellipse(cx, cy, rx, ry, 1);
        float ix = cx + s.look_x * 0.6f, iy = cy + s.look_y * 0.8f;
        float ir = mood == PlantMood::Surprised ? 4.0f : 6.0f;
        for (int y = (int)(iy - ir - 2); y <= (int)(iy + ir + 2); y++)
            for (int x = (int)(ix - ir - 1); x <= (int)(ix + ir + 1); x++)
                if (In(x, y, ix, iy, ir, ir + 1) && In(x, y, cx, cy, rx - 1, std::max(ry - 1, 0.5f))) Px(x, y, 0);
        if (ry > 4) {  // brillos
            Dot(ix - 2, iy - 3, 1.6f, 1);
            Dot(ix + 2.5f, iy + 2.5f, 0.6f, 1);
        }
    }

    void DrawMouth(const PlantFaceState& s, PlantMood mood) {
        const float x = kCx, y = kMouthY;
        if (s.speaking && s.mouth > 0.08f) {
            float rx = 3.5f + 3.5f * s.mouth, ry = 1.5f + 4.5f * s.mouth;
            Ellipse(x, y, rx, ry, 1);
            if (ry > 3) Ellipse(x, y, rx - 1.5f, ry - 1.5f, 0);
            return;
        }
        switch (mood) {
            case PlantMood::Surprised:
                Ellipse(x, y, 3.5f, 4, 1);
                Ellipse(x, y, 2, 2.5f, 0);
                break;
            case PlantMood::Sad:
            case PlantMood::Angry:
                Bezier(x - 7, y + 3, x, y - 5, x + 7, y + 3, 0.8f);
                break;
            case PlantMood::Happy:
            case PlantMood::Love:
                Bezier(x - 8, y - 3, x, y + 9, x + 8, y - 3, 1.0f);
                break;
            case PlantMood::Sleepy:
                Bezier(x - 3, y, x, y, x + 3, y, 0.6f);
                break;
            default:
                Bezier(x - 6, y - 2, x, y + 5, x + 6, y - 2, 0.8f);
                break;
        }
    }

    void Cheek(int x) {
        for (int i = 0; i < 3; i++) {
            Px(x + i * 2, kEyeY + 14, 1);
            Px(x + i * 2 + 1, kEyeY + 13, 1);
        }
    }

    void Drop(int x, int y) {  // gota de 5x7
        static const uint8_t g[7] = {4, 4, 14, 14, 31, 31, 14};
        Glyph(x - 2, y, g);
    }

    void DrawSweat(uint32_t frame) {  // gotita de sudor que baja por la frente
        Drop(kCx + 38, 26 + (int)((frame / 3) % 16));
    }

    void DrawRain(uint32_t frame) {
        static const int xs[] = {4, 16, 76, 88};
        for (int i = 0; i < 4; i++) Drop(xs[i], (int)((frame * 2 + i * 23) % 72) - 6);
    }

    void DrawTank(const PlantFaceState& s) {
        const int x0 = 104, x1 = 121, y0 = 3, y1 = 49;
        for (int x = x0 + 2; x <= x1 - 2; x++) { Px(x, y0, 1); Px(x, y1, 1); }
        for (int y = y0 + 2; y <= y1 - 2; y++) { Px(x0, y, 1); Px(x1, y, 1); }
        Px(x0 + 1, y0 + 1, 1); Px(x1 - 1, y0 + 1, 1); Px(x0 + 1, y1 - 1, 1); Px(x1 - 1, y1 - 1, 1);

        if (s.humidity < 0) {  // sensor desconectado: signo de interrogacion
            Glyph(110, 22, kQuestion);
            Text(107, 55, "--");
            return;
        }
        int level = (y1 - y0 - 4) * std::min(s.humidity, 100) / 100;
        for (int x = x0 + 3; x <= x1 - 3; x++) {
            int wave = (int)lroundf(sinf((x + (int)s.frame * 0.4f) * 0.7f));
            for (int y = std::max(y1 - 2 - level + (level > 3 ? wave : 0), y0 + 3); y <= y1 - 3; y++)
                Px(x, y, 1);
        }
        char t[8];
        int n = std::clamp(s.humidity, 0, 100), i = 0;
        if (n >= 100) t[i++] = '1';
        if (n >= 10) t[i++] = (char)('0' + (n / 10) % 10);
        t[i++] = (char)('0' + n % 10);
        t[i++] = '%';
        t[i] = 0;
        Text(113 - (i * 6 - 1) / 2, 55, t);
    }

    // Letras de 5x7: cada fila son 5 bits
    static constexpr uint8_t kQuestion[7] = {14, 17, 1, 2, 4, 0, 4};
    void Glyph(int x, int y, const uint8_t* g) {
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (g[r] & (16 >> c)) Px(x + c, y + r, 1);
    }
    void Text(int x, int y, const char* t) {
        static const uint8_t digits[10][7] = {
            {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},    {14, 17, 1, 2, 4, 8, 31},
            {31, 2, 4, 2, 1, 17, 14},     {2, 6, 10, 18, 31, 2, 2},   {31, 16, 30, 1, 1, 17, 14},
            {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},     {14, 17, 17, 14, 17, 17, 14},
            {14, 17, 17, 15, 1, 2, 12}};
        static const uint8_t percent[7] = {24, 25, 2, 4, 8, 19, 3};
        static const uint8_t dash[7] = {0, 0, 0, 31, 0, 0, 0};
        for (; *t; t++, x += 6) {
            if (*t >= '0' && *t <= '9') Glyph(x, y, digits[*t - '0']);
            else if (*t == '%') Glyph(x, y, percent);
            else if (*t == '-') Glyph(x, y, dash);
        }
    }
};

#endif  // __PLANT_FACE_H__
