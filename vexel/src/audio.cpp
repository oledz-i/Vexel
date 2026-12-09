#include "audio.h"
#include "fsutil.h"
#include "settings.h"
#include "themes.h"

#include <condition_variable>
#include <libatrac9.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <random>
#include <xaudio2.h>

namespace vexel::audio {

// ---------------------------------------------------------------------------
// Decoders
// ---------------------------------------------------------------------------
struct Decoder {
    int rate = 48000;
    int channels = 2;
    std::string title;
    virtual ~Decoder() = default;
    virtual size_t read(float *out, size_t frames) = 0; // interleaved
};

struct SynthDecoder : Decoder {
    SynthTrack track;
    explicit SynthDecoder(int id) : track(id, 48000) {
        title = std::string("Vexel - ") + SynthTrack::name(id);
    }
    size_t read(float *out, size_t frames) override { return track.render(out, frames); }
};

// ATRAC9 (.at9), the format Vita themes and firmware use
struct At9Decoder : Decoder {
    std::vector<uint8_t> file;
    size_t data_pos = 0, data_end = 0;
    void *handle = nullptr;
    Atrac9CodecInfo info{};
    std::vector<int16_t> pcm;
    size_t pcm_pos = 0, pcm_len = 0;
    int loops_left = 1;

    bool open(const std::wstring &path) {
        if (!fsx::read_file(path, file) || file.size() < 64 || memcmp(file.data(), "RIFF", 4) != 0)
            return false;
        uint8_t config[4] = {};
        bool have_fmt = false;
        size_t p = 12;
        while (p + 8 <= file.size()) {
            uint32_t size = *(uint32_t *)&file[p + 4];
            if (memcmp(&file[p], "fmt ", 4) == 0 && size >= 48) {
                memcpy(config, &file[p + 8 + 44], 4);
                have_fmt = true;
            } else if (memcmp(&file[p], "data", 4) == 0) {
                data_pos = p + 8;
                data_end = std::min(file.size(), data_pos + size);
            }
            p += 8 + size + (size & 1);
        }
        if (!have_fmt || data_pos == 0)
            return false;
        handle = Atrac9GetHandle();
        if (!handle || Atrac9InitDecoder(handle, config) != 0)
            return false;
        Atrac9GetCodecInfo(handle, &info);
        rate = info.samplingRate;
        channels = info.channels;
        pcm.resize((size_t)info.frameSamples * info.channels);
        title = narrow(fsx::filename(path));
        return rate > 0 && channels > 0;
    }
    ~At9Decoder() override {
        if (handle)
            Atrac9ReleaseHandle(handle);
    }
    bool decode_frame() {
        if (data_pos + 1 >= data_end) {
            if (loops_left-- <= 0)
                return false;
            // Loop once more from the start (Vita BGM is made to loop)
            size_t p = 12;
            while (p + 8 <= file.size()) {
                uint32_t size = *(uint32_t *)&file[p + 4];
                if (memcmp(&file[p], "data", 4) == 0) {
                    data_pos = p + 8;
                    break;
                }
                p += 8 + size + (size & 1);
            }
        }
        int used = 0;
        if (Atrac9Decode(handle, &file[data_pos], pcm.data(), &used) != 0 || used <= 0)
            return false;
        data_pos += (size_t)used;
        pcm_pos = 0;
        pcm_len = (size_t)info.frameSamples;
        return true;
    }
    size_t read(float *out, size_t frames) override {
        size_t done = 0;
        while (done < frames) {
            if (pcm_pos >= pcm_len && !decode_frame())
                break;
            size_t n = std::min(frames - done, pcm_len - pcm_pos);
            for (size_t i = 0; i < n * channels; ++i)
                out[done * channels + i] = pcm[pcm_pos * channels + i] / 32768.f;
            pcm_pos += n;
            done += n;
        }
        return done;
    }
};

// Anything Media Foundation can decode (mp3, aac/m4a, wma, wav, flac)
struct MfDecoder : Decoder {
    ComPtr<IMFSourceReader> reader;
    std::vector<float> buf;
    size_t buf_pos = 0;
    bool eof = false;

    bool open(const std::wstring &path) {
        using namespace winrt::Windows::Storage;
        try {
            StorageFile f = StorageFile::GetFileFromPathAsync(path).get();
            auto stream = f.OpenAsync(FileAccessMode::Read).get();
            ComPtr<IMFByteStream> bs;
            if (FAILED(MFCreateMFByteStreamOnStreamEx(reinterpret_cast<IUnknown *>(winrt::get_abi(stream)), &bs)))
                return false;
            if (FAILED(MFCreateSourceReaderFromByteStream(bs.Get(), nullptr, &reader)))
                return false;
        } catch (...) {
            return false;
        }
        ComPtr<IMFMediaType> type;
        MFCreateMediaType(&type);
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get())))
            return false;
        ComPtr<IMFMediaType> actual;
        reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual);
        UINT32 r = 0, c = 0;
        actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
        actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
        rate = (int)r;
        channels = (int)c;
        title = narrow(fsx::filename(path));
        size_t dot = title.find_last_of('.');
        if (dot != std::string::npos)
            title = title.substr(0, dot);
        return rate > 0 && channels > 0 && channels <= 8;
    }
    size_t read(float *out, size_t frames) override {
        size_t done = 0;
        while (done < frames) {
            if (buf_pos >= buf.size()) {
                if (eof)
                    break;
                DWORD flags = 0;
                ComPtr<IMFSample> sample;
                if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample)) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                    eof = true;
                    break;
                }
                if (!sample)
                    continue;
                ComPtr<IMFMediaBuffer> mb;
                sample->ConvertToContiguousBuffer(&mb);
                BYTE *data = nullptr;
                DWORD len = 0;
                mb->Lock(&data, nullptr, &len);
                buf.assign((float *)data, (float *)(data + len));
                mb->Unlock();
                buf_pos = 0;
            }
            size_t avail = (buf.size() - buf_pos) / channels;
            size_t n = std::min(frames - done, avail);
            memcpy(out + done * channels, buf.data() + buf_pos, n * channels * sizeof(float));
            buf_pos += n * channels;
            done += n;
        }
        return done;
    }
};

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------
struct VoiceCallback : IXAudio2VoiceCallback {
    HANDLE event = CreateEventEx(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    void STDMETHODCALLTYPE OnBufferEnd(void *) override { SetEvent(event); }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) override {}
    void STDMETHODCALLTYPE OnLoopEnd(void *) override {}
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT) override {}
};

static ComPtr<IXAudio2> g_xa;
static IXAudio2MasteringVoice *g_master = nullptr;
static IXAudio2SubmixVoice *g_music_bus = nullptr;
static IXAudio2SubmixVoice *g_sfx_bus = nullptr;
static std::vector<IXAudio2SourceVoice *> g_sfx_voices;
static size_t g_sfx_next = 0;
static std::map<Sfx, std::vector<float>> g_sfx;

static std::thread g_thread;
static std::atomic<bool> g_quit{false};
static std::atomic<bool> g_menu_active{true};
static std::atomic<bool> g_skip{false};
static std::atomic<bool> g_rescan{true};
static std::mutex g_mutex;
static std::string g_now_playing;

void apply_settings() {
    if (!g_xa)
        return;
    float master = settings().get_float("audio.master", 1.0f);
    float music = settings().get_bool("music.enabled", true) ? settings().get_float("music.volume", 0.55f) : 0.f;
    float sfx = settings().get_bool("sfx.enabled", true) ? settings().get_float("sfx.volume", 0.7f) : 0.f;
    g_master->SetVolume(master);
    if (g_music_bus)
        g_music_bus->SetVolume(music);
    if (g_sfx_bus)
        g_sfx_bus->SetVolume(sfx);
}

static std::unique_ptr<Decoder> open_track(const std::wstring &path) {
    std::wstring ext = fsx::extension_lower(path);
    if (ext == L".at9") {
        auto d = std::make_unique<At9Decoder>();
        if (d->open(path))
            return d;
        return nullptr;
    }
    auto d = std::make_unique<MfDecoder>();
    if (d->open(path))
        return d;
    return nullptr;
}

static void music_thread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    std::mt19937 rng((unsigned)std::time(nullptr));
    std::vector<std::wstring> vita, mine;
    int synth_next = (int)(rng() % SynthTrack::kTrackCount);
    int turn = 0;
    VoiceCallback cb;

    while (!g_quit) {
        if (g_rescan.exchange(false)) {
            vita = vita_music_files();
            mine.clear();
            for (auto &e : fsx::list_dir(paths().music)) {
                std::wstring ext = fsx::extension_lower(e.name);
                if (!e.is_dir && (ext == L".mp3" || ext == L".wav" || ext == L".wma" || ext == L".m4a" || ext == L".aac" || ext == L".flac" || ext == L".at9"))
                    mine.push_back(fsx::join(paths().music, e.name));
            }
            std::shuffle(mine.begin(), mine.end(), rng);
        }
        if (!g_menu_active || !settings().get_bool("music.enabled", true)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            continue;
        }

        // Pick the next track, alternating sources so it never feels repetitive
        auto mode = (MusicMode)settings().get_int("music.mode", 0);
        std::unique_ptr<Decoder> dec;
        for (int attempt = 0; attempt < 6 && !dec; ++attempt) {
            int source; // 0 vexel, 1 vita, 2 mine
            switch (mode) {
            case MusicMode::VitaOnly: source = 1; break;
            case MusicMode::VexelOnly: source = 0; break;
            case MusicMode::MineOnly: source = 2; break;
            default: {
                static const int order[] = {1, 0, 2, 0, 1, 2};
                source = order[turn++ % 6];
            }
            }
            if (source == 1 && !vita.empty())
                dec = open_track(vita[rng() % vita.size()]);
            else if (source == 2 && !mine.empty()) {
                std::wstring p = mine.front();
                std::rotate(mine.begin(), mine.begin() + 1, mine.end());
                dec = open_track(p);
            } else if (source == 0 || (vita.empty() && mine.empty()) || mode == MusicMode::Mix) {
                dec = std::make_unique<SynthDecoder>(synth_next);
                synth_next = (synth_next + 1 + (int)(rng() % 3)) % SynthTrack::kTrackCount;
            }
        }
        if (!dec) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        {
            std::lock_guard<std::mutex> l(g_mutex);
            g_now_playing = dec->title;
        }

        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fmt.nChannels = (WORD)dec->channels;
        fmt.nSamplesPerSec = (DWORD)dec->rate;
        fmt.wBitsPerSample = 32;
        fmt.nBlockAlign = (WORD)(fmt.nChannels * 4);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        IXAudio2SourceVoice *voice = nullptr;
        XAUDIO2_SEND_DESCRIPTOR send{0, g_music_bus};
        XAUDIO2_VOICE_SENDS sends{1, &send};
        if (FAILED(g_xa->CreateSourceVoice(&voice, &fmt, 0, 4.0f, &cb, &sends))) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        constexpr size_t kFrames = 8192;
        constexpr int kBufs = 3;
        std::vector<float> bufs[kBufs];
        for (auto &b : bufs)
            b.resize(kFrames * dec->channels);
        int which = 0;
        bool ended = false;
        float vol = 0.f;
        voice->SetVolume(0.f);
        voice->Start();
        auto submit = [&]() -> bool {
            size_t n = dec->read(bufs[which].data(), kFrames);
            if (n == 0)
                return false;
            XAUDIO2_BUFFER xb{};
            xb.AudioBytes = (UINT32)(n * dec->channels * sizeof(float));
            xb.pAudioData = (const BYTE *)bufs[which].data();
            voice->SubmitSourceBuffer(&xb);
            which = (which + 1) % kBufs;
            return true;
        };
        for (int i = 0; i < kBufs - 1; ++i)
            if (!submit())
                ended = true;
        bool fading_out = false;
        while (!g_quit) {
            WaitForSingleObjectEx(cb.event, 50, FALSE);
            // Fade in, or fade out when skipping / leaving the menu
            bool leave = g_skip || !g_menu_active || g_rescan || !settings().get_bool("music.enabled", true);
            if (leave)
                fading_out = true;
            vol = fading_out ? std::max(0.f, vol - 0.06f) : std::min(1.f, vol + 0.04f);
            voice->SetVolume(vol);
            if (fading_out && vol <= 0.f)
                break;
            XAUDIO2_VOICE_STATE st{};
            voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (!ended && st.BuffersQueued < (UINT32)kBufs - 1)
                if (!submit())
                    ended = true;
            if (ended && st.BuffersQueued == 0)
                break;
        }
        g_skip = false;
        voice->Stop();
        voice->FlushSourceBuffers();
        voice->DestroyVoice();
        // Short breath between songs
        for (int i = 0; i < 20 && !g_quit && !g_skip; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    MFShutdown();
    CoUninitialize();
}

bool init() {
    if (FAILED(XAudio2Create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)))
        return false;
    if (FAILED(g_xa->CreateMasteringVoice(&g_master)))
        return false;
    g_xa->CreateSubmixVoice(&g_music_bus, 2, 48000);
    g_xa->CreateSubmixVoice(&g_sfx_bus, 2, 48000);

    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = 48000;
    fmt.wBitsPerSample = 32;
    fmt.nBlockAlign = 8;
    fmt.nAvgBytesPerSec = 48000 * 8;
    XAUDIO2_SEND_DESCRIPTOR send{0, g_sfx_bus};
    XAUDIO2_VOICE_SENDS sends{1, &send};
    for (int i = 0; i < 6; ++i) {
        IXAudio2SourceVoice *v = nullptr;
        if (SUCCEEDED(g_xa->CreateSourceVoice(&v, &fmt, 0, 2.0f, nullptr, &sends))) {
            v->Start();
            g_sfx_voices.push_back(v);
        }
    }
    for (Sfx s : {Sfx::Move, Sfx::Select, Sfx::Back, Sfx::Page, Sfx::Open, Sfx::Error, Sfx::Boot})
        g_sfx[s] = make_sfx(s, 48000);
    apply_settings();
    g_thread = std::thread(music_thread);
    return true;
}

void shutdown() {
    g_quit = true;
    if (g_thread.joinable())
        g_thread.join();
    for (auto *v : g_sfx_voices)
        v->DestroyVoice();
    g_sfx_voices.clear();
    if (g_music_bus)
        g_music_bus->DestroyVoice();
    if (g_sfx_bus)
        g_sfx_bus->DestroyVoice();
    if (g_master)
        g_master->DestroyVoice();
    g_xa.Reset();
}

void play_sfx(Sfx s) {
    if (g_sfx_voices.empty() || !settings().get_bool("sfx.enabled", true))
        return;
    auto &buf = g_sfx[s];
    if (buf.empty())
        return;
    IXAudio2SourceVoice *v = g_sfx_voices[g_sfx_next++ % g_sfx_voices.size()];
    v->FlushSourceBuffers();
    XAUDIO2_BUFFER xb{};
    xb.AudioBytes = (UINT32)(buf.size() * sizeof(float));
    xb.pAudioData = (const BYTE *)buf.data();
    v->SubmitSourceBuffer(&xb);
}

void set_menu_active(bool active) { g_menu_active = active; }
void next_track() { g_skip = true; }
void rescan_music() { g_rescan = true; }

std::string now_playing() {
    std::lock_guard<std::mutex> l(g_mutex);
    return g_now_playing;
}

} // namespace vexel::audio
