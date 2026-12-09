#include "synth.h"

#include <array>

namespace vexel {

static constexpr double kPi = 3.14159265358979323846;

static double midi_hz(double n) { return 440.0 * std::pow(2.0, (n - 69.0) / 12.0); }

const char *SynthTrack::name(int id) {
    static const char *names[kTrackCount] = {
        "Morning Signal", "Glass Garden", "Soft Circuit", "Night Bus", "Blue Hour",
        "Paper Planes", "Low Tide", "Neon Rain", "Weekend", "Afterglow"};
    return names[((id % kTrackCount) + kTrackCount) % kTrackCount];
}

uint32_t SynthTrack::rand() {
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return seed_;
}

SynthTrack::SynthTrack(int id, int sample_rate) : id_(id), rate_(sample_rate) {
    seed_ = 0x9E3779B9u ^ (uint32_t)(id * 7919 + 17);
    // Per-track character
    static const int roots[] = {60, 62, 57, 55, 63, 65, 58, 61, 64, 59};
    static const double tempos[] = {92, 84, 100, 76, 88, 108, 72, 96, 112, 80};
    root_ = roots[id % 10];
    bpm_ = tempos[id % 10];
    step_len_ = 60.0 / bpm_ / 2.0; // eighth notes
    // Chord progressions (scale degrees, major/minor flavours)
    static const std::vector<std::vector<std::array<int, 4>>> progs = {
        {{0, 4, 7, 11}, {9, 12, 16, 19}, {5, 9, 12, 16}, {7, 11, 14, 17}},  // I maj7 - vi - IV - V
        {{2, 5, 9, 12}, {7, 11, 14, 17}, {0, 4, 7, 11}, {9, 12, 16, 19}},  // ii - V - I - vi
        {{0, 4, 7, 14}, {5, 9, 12, 16}, {9, 12, 16, 19}, {5, 9, 12, 17}},  // I - IV - vi - IV
        {{9, 12, 16, 19}, {5, 9, 12, 16}, {0, 4, 7, 11}, {7, 11, 14, 19}}, // vi - IV - I - V
        {{0, 4, 7, 11}, {4, 7, 11, 14}, {5, 9, 12, 16}, {5, 8, 12, 15}},   // I - iii - IV - iv
    };
    progression_ = progs[id % progs.size()];
    scale_ = {0, 2, 4, 7, 9, 12, 14, 16, 19, 21}; // major pentatonic, two octaves
    keys_mix_ = 0.55f + 0.1f * (id % 3);
    pluck_mix_ = (id % 2) ? 0.5f : 0.3f;
    bell_mix_ = (id % 4 == 1) ? 0.35f : 0.18f;
    pad_mix_ = (id % 3 == 2) ? 0.35f : 0.22f;
    hat_mix_ = (id % 5 == 3) ? 0.0f : 0.12f;
    length_ = 140 + (id % 4) * 15;
    delay_l_.assign((size_t)(rate_ * 0.43), 0.f);
    delay_r_.assign((size_t)(rate_ * 0.37), 0.f);
}

void SynthTrack::trigger(int kind, double freq, double amp, double decay, float pan) {
    for (auto &v : voices_) {
        if (!v.active) {
            v = {};
            v.active = true;
            v.kind = kind;
            v.freq = freq;
            v.amp = amp;
            v.decay = decay;
            v.pan = pan;
            return;
        }
    }
}

void SynthTrack::schedule_step() {
    int bar = step_ / 8;
    int beat = step_ % 8;
    const auto &chord = progression_[(size_t)(bar / 2) % progression_.size()];
    int section = (bar / 8) % 4; // intro / A / B / A
    double base = root_;

    // Chords: soft keys on 1 and the "and" of 3
    if (beat == 0 || (beat == 5 && section != 0)) {
        for (int i = 0; i < 4; ++i)
            trigger(0, midi_hz(base + chord[i] - 12), 0.10 * keys_mix_, 2.2, 0.35f + 0.1f * i);
    }
    // Pad swells at the start of each chord
    if (beat == 0 && (bar % 2) == 0) {
        trigger(3, midi_hz(base + chord[0] - 12), 0.08 * pad_mix_, 4.5, 0.3f);
        trigger(3, midi_hz(base + chord[2] - 12), 0.07 * pad_mix_, 4.5, 0.7f);
    }
    // Bass
    if (section != 0 && (beat == 0 || beat == 3 || beat == 6))
        trigger(1, midi_hz(base + chord[0] - 24), 0.22, beat == 0 ? 0.9 : 0.4, 0.5f);
    // Melody: pentatonic phrases that follow the chord
    if (section >= 1) {
        bool play = (rand() % 100) < (section == 2 ? 62u : 48u);
        if (beat == 0)
            play = true;
        if (play) {
            int step = (int)(rand() % 5) - 2;
            melody_note_ = std::clamp(melody_note_ + step, 0, (int)scale_.size() - 1);
            if (beat == 0) {
                // land on a chord tone
                int target = chord[(rand() % 3)] % 12;
                for (int i = 0; i < (int)scale_.size(); ++i)
                    if (scale_[i] % 12 == target) {
                        melody_note_ = i;
                        break;
                    }
            }
            double note = base + scale_[melody_note_] + 12;
            trigger(2, midi_hz(note), 0.11 * pluck_mix_, 0.7, 0.6f);
            if ((rand() % 100) < 25)
                trigger(4, midi_hz(note + 12), 0.05 * bell_mix_, 1.6, 0.25f);
        }
    }
    // Light hats
    if (section >= 1 && hat_mix_ > 0 && (beat % 2 == 1))
        hat_env_ = 1.f;
    ++step_;
}

float SynthTrack::sample_voice(Voice &v) {
    double dt = 1.0 / rate_;
    v.age += dt;
    double env;
    switch (v.kind) {
    case 3: { // pad: slow attack
        double a = std::min(1.0, v.age / 1.2);
        env = a * std::exp(-v.age / v.decay);
        break;
    }
    default:
        env = std::min(1.0, v.age / 0.004) * std::exp(-v.age / v.decay);
    }
    if (env < 0.0005 && v.age > 0.05) {
        v.active = false;
        return 0.f;
    }
    double s = 0;
    v.phase += v.freq * dt;
    if (v.phase > 1)
        v.phase -= 1;
    switch (v.kind) {
    case 0: { // electric piano: FM with a decaying modulator
        double mod = std::sin(2 * kPi * v.phase * 2.0) * (1.2 * std::exp(-v.age * 3.0));
        s = std::sin(2 * kPi * v.phase + mod);
        break;
    }
    case 1: { // round bass
        s = std::sin(2 * kPi * v.phase) + 0.25 * std::sin(4 * kPi * v.phase);
        break;
    }
    case 2: { // pluck
        double mod = std::sin(2 * kPi * v.phase * 3.0) * (0.8 * std::exp(-v.age * 8.0));
        s = std::sin(2 * kPi * v.phase + mod);
        break;
    }
    case 3: { // warm pad (two detuned sines)
        v.phase2 += v.freq * 1.004 * dt;
        if (v.phase2 > 1)
            v.phase2 -= 1;
        s = 0.5 * (std::sin(2 * kPi * v.phase) + std::sin(2 * kPi * v.phase2));
        break;
    }
    case 4: { // bell
        double mod = std::sin(2 * kPi * v.phase * 3.5) * (2.0 * std::exp(-v.age * 2.0));
        s = std::sin(2 * kPi * v.phase + mod);
        break;
    }
    }
    return (float)(s * env * v.amp);
}

size_t SynthTrack::render(float *out, size_t frames) {
    if (time_ >= length_)
        return 0;
    double dt = 1.0 / rate_;
    size_t i = 0;
    for (; i < frames && time_ < length_; ++i) {
        if (time_ >= next_step_) {
            schedule_step();
            next_step_ += step_len_;
        }
        float l = 0, r = 0;
        for (auto &v : voices_) {
            if (!v.active)
                continue;
            float s = sample_voice(v);
            l += s * (1.f - v.pan);
            r += s * v.pan;
        }
        if (hat_env_ > 0.001f) {
            noise_ = noise_ * 1664525u + 1013904223u;
            float n = ((noise_ >> 9) / 8388608.f) * 2.f - 1.f;
            static float hp = 0;
            float h = n - hp;
            hp = n;
            hat_env_ *= 0.9993f;
            l += h * hat_env_ * hat_mix_ * 0.08f;
            r += h * hat_env_ * hat_mix_ * 0.1f;
        }
        // Stereo delay for space
        float dl = delay_l_[delay_pos_ % delay_l_.size()];
        float dr = delay_r_[delay_pos_ % delay_r_.size()];
        delay_l_[delay_pos_ % delay_l_.size()] = l * 0.5f + dr * 0.38f;
        delay_r_[delay_pos_ % delay_r_.size()] = r * 0.5f + dl * 0.38f;
        ++delay_pos_;
        l += dl * 0.35f;
        r += dr * 0.35f;
        // Gentle low-pass and soft clip
        lp_l_ += (l - lp_l_) * 0.35f;
        lp_r_ += (r - lp_r_) * 0.35f;
        // Fade in / out
        float fade = (float)std::min({1.0, time_ / 3.0, (length_ - time_) / 5.0});
        out[i * 2] = std::tanh(lp_l_ * 2.2f) * fade;
        out[i * 2 + 1] = std::tanh(lp_r_ * 2.2f) * fade;
        time_ += dt;
    }
    return i;
}

std::vector<float> make_sfx(Sfx s, int rate) {
    auto tone = [&](std::vector<float> &buf, double start, double f0, double f1, double dur, double amp, double decay) {
        size_t a = (size_t)(start * rate), n = (size_t)(dur * rate);
        if (buf.size() < (a + n) * 2)
            buf.resize((a + n) * 2, 0.f);
        double ph = 0;
        for (size_t i = 0; i < n; ++i) {
            double t = (double)i / rate;
            double f = f0 + (f1 - f0) * (t / dur);
            ph += f / rate;
            double env = std::min(1.0, t / 0.003) * std::exp(-t / decay);
            double v = std::sin(2 * kPi * ph + 0.6 * std::sin(2 * kPi * ph * 2) * std::exp(-t * 20)) * env * amp;
            buf[(a + i) * 2] += (float)v;
            buf[(a + i) * 2 + 1] += (float)v;
        }
    };
    std::vector<float> b;
    switch (s) {
    case Sfx::Move: tone(b, 0, 1320, 1320, 0.06, 0.10, 0.025); break;
    case Sfx::Select: tone(b, 0, 880, 880, 0.12, 0.16, 0.05); tone(b, 0.045, 1320, 1320, 0.14, 0.12, 0.06); break;
    case Sfx::Back: tone(b, 0, 990, 660, 0.12, 0.14, 0.05); break;
    case Sfx::Page: tone(b, 0, 700, 1050, 0.10, 0.10, 0.04); break;
    case Sfx::Open: tone(b, 0, 660, 660, 0.3, 0.14, 0.12); tone(b, 0.07, 990, 990, 0.3, 0.12, 0.12); tone(b, 0.14, 1320, 1320, 0.4, 0.10, 0.18); break;
    case Sfx::Error: tone(b, 0, 300, 280, 0.18, 0.18, 0.08); break;
    case Sfx::Boot: tone(b, 0, 523, 523, 1.2, 0.12, 0.5); tone(b, 0.12, 784, 784, 1.2, 0.10, 0.5); tone(b, 0.24, 1047, 1047, 1.4, 0.09, 0.6); tone(b, 0.36, 1568, 1568, 1.6, 0.05, 0.7); break;
    }
    return b;
}

} // namespace vexel
