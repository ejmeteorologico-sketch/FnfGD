// Genera las flechas a partir del audio (no depende del juego).
#pragma once
#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

namespace chart {

struct Note { float time; int lane; bool done = false; };

struct Tier {
    char const* name;   // categoria del nivel
    char const* rival;  // nombre del rival
    float gap;          // separacion minima entre flechas (s)
    float speed;        // velocidad de las flechas
    float sense;        // menor = mas flechas
    float window;       // margen para acertar (s)
    float damage;       // vida que se pierde al fallar
    float doubles;      // probabilidad de flecha doble
};

inline Tier const TIERS[10] = {
    {"Easy",          "Bloquin",   0.55f, 150.f, 1.9f, 0.18f, 0.04f, 0.00f},
    {"Normal",        "Rombo",     0.45f, 170.f, 1.7f, 0.17f, 0.05f, 0.00f},
    {"Hard",          "Triton",    0.36f, 195.f, 1.6f, 0.16f, 0.06f, 0.02f},
    {"Harder",        "Hexa",      0.30f, 220.f, 1.5f, 0.15f, 0.07f, 0.05f},
    {"Insane",        "Vortice",   0.24f, 250.f, 1.4f, 0.14f, 0.08f, 0.08f},
    {"Easy Demon",    "Diablillo", 0.21f, 270.f, 1.35f,0.135f,0.09f, 0.10f},
    {"Medium Demon",  "Brasa",     0.18f, 295.f, 1.3f, 0.13f, 0.10f, 0.14f},
    {"Hard Demon",    "Infierno",  0.15f, 320.f, 1.25f,0.12f, 0.11f, 0.18f},
    {"Insane Demon",  "Abismo",    0.13f, 345.f, 1.2f, 0.11f, 0.12f, 0.22f},
    {"Extreme Demon", "El Final",  0.11f, 375.f, 1.15f,0.10f, 0.14f, 0.28f},
};

// mono: muestras entre -1 y 1
inline std::vector<Note> generate(std::vector<float> const& mono, int rate, Tier const& tier) {
    std::vector<Note> notes;
    int hop = std::max(1, rate / 100);  // bloques de 10 ms
    int frames = (int)(mono.size() / hop);
    std::vector<float> flux(frames, 0.f), zero(frames, 0.f);
    float prev = 0.f;
    for (int f = 0; f < frames; f++) {
        float e = 0.f;
        for (int i = 0; i < hop; i++) {
            float x = mono[f * hop + i];
            e += x * x;
            if (i && (x > 0) != (mono[f * hop + i - 1] > 0)) zero[f] += 1.f;
        }
        e = std::sqrt(e / hop);
        flux[f] = std::max(0.f, e - prev);
        prev = e;
    }
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    float last = -10.f;
    int lastLane = 0;
    for (int f = 1; f + 1 < frames; f++) {
        float t = f * hop / (float)rate;
        if (t < 0.5f || t - last < tier.gap) continue;
        int a = std::max(0, f - 50), b = std::min(frames, f + 50);
        float mean = 0.f;
        for (int k = a; k < b; k++) mean += flux[k];
        mean /= (b - a);
        if (flux[f] < 0.015f || flux[f] < mean * tier.sense) continue;
        if (flux[f] < flux[f - 1] || flux[f] < flux[f + 1]) continue;
        int lane = ((int)(zero[f] / 8.f) + (int)(unit(rng) * 4)) % 4;
        if (lane == lastLane && t - last < 0.2f) lane = (lane + 1) % 4;
        notes.push_back({t, lane});
        if (unit(rng) < tier.doubles) notes.push_back({t, (lane + 2) % 4});
        last = t;
        lastLane = lane;
    }
    return notes;
}

// respaldo si no se puede leer el audio: ritmo fijo
inline std::vector<Note> fallback(float length, Tier const& tier) {
    std::vector<Note> notes;
    float step = std::max(tier.gap, 0.25f);
    int i = 0;
    for (float t = 1.f; t < length - 1.f; t += step, i++) notes.push_back({t, (i * 3 + i / 4) % 4});
    return notes;
}

}
