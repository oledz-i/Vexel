#pragma once
#include "pch.h"

namespace vexel {

// Vexel's own menu music: calm, melodic tracks generated in real time.
// Each track id gives a different key, tempo, chord progression and sound.
class SynthTrack {
public:
    static constexpr int kTrackCount = 10;
    static const char *name(int id);

    explicit SynthTrack(int id, int sample_rate = 48000);
    // Renders interleaved stereo float frames. Returns frames written (0 at the end).
    size_t render(float *out, size_t frames);
    double length_seconds() const { return length_; }

private:
    struct Voice {
        double freq = 0, phase = 0, phase2 = 0;
        double age = 0, decay = 1.0, amp = 0;
        int kind = 0; // 0 keys, 1 bass, 2 pluck, 3 pad, 4 bell
        float pan = 0.5f;
        bool active = false;
    };
    void schedule_step();
    void trigger(int kind, double freq, double amp, double decay, float pan);
    float sample_voice(Voice &v);
    uint32_t rand();

    int id_;
    int rate_;
    double bpm_, step_len_, time_ = 0, next_step_ = 0, length_ = 150;
    int step_ = 0;
    int root_ = 0;
    std::vector<std::array<int, 4>> progression_;
    std::vector<int> scale_;
    std::array<Voice, 48> voices_{};
    std::vector<float> delay_l_, delay_r_;
    size_t delay_pos_ = 0;
    float lp_l_ = 0, lp_r_ = 0;
    uint32_t seed_;
    int melody_note_ = 0;
    float keys_mix_, pluck_mix_, bell_mix_, pad_mix_, hat_mix_;
    double hat_phase_ = 0;
    float hat_env_ = 0;
    uint32_t noise_ = 1234567;
};

// Short UI sound effects
enum class Sfx { Move, Select, Back, Page, Open, Error, Boot };
std::vector<float> make_sfx(Sfx s, int sample_rate);

} // namespace vexel
