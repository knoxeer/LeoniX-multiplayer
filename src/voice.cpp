// project: TheVild
#include "suite.h"
#include "parts.h"

#include <map>
#include <mmsystem.h>
#include <opus.h>

#pragma comment(lib, "winmm.lib")

namespace tv {
namespace {
constexpr int RATE = 48000, FRAME = 960;  // 20 мс
constexpr int IN_BUFFERS = 4, OUT_BUFFERS = 3, START_FRAMES = 2, KEEP_FRAMES = 12;
constexpr ULONGLONG SPEAKER_IDLE_MS = 1500, SHOWN_MS = 400;

struct Speaker {
    OpusDecoder* decoder = nullptr;
    std::deque<int16_t> pcm;
    std::string nick;
    uint16_t seq = 0;
    bool started = false, playing = false;
    ULONGLONG heard = 0;
};

struct Voice {
    std::mutex lock;
    std::thread thread;
    std::atomic<bool> quit{false}, talking{false}, mic_failed{false}, sending{false};
    std::atomic<int> volume{100};
    coop::Lobby* lobby = nullptr;
    std::string nick;
    std::vector<std::pair<std::string, ULONGLONG>> heard;  // кто говорил и когда: для окна
};
Voice* voice = nullptr;
std::mutex input_lock;
std::string input_name;  // выбранный в лаунчере микрофон; "" — по умолчанию
std::atomic<int> input_gain{100};

// Номер устройства по имени: номера меняются, когда микрофоны подключают и отключают, имена — нет.
UINT input_device()
{
    std::string wanted;
    {
        std::lock_guard<std::mutex> guard(input_lock);
        wanted = input_name;
    }
    for (UINT i = 0; !wanted.empty() && i < waveInGetNumDevs(); ++i) {
        WAVEINCAPSW caps{};
        if (waveInGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
        char name[MAXPNAMELEN * 4]{};
        WideCharToMultiByte(CP_UTF8, 0, caps.szPname, -1, name, sizeof name, nullptr, nullptr);
        if (wanted == name) return i;
    }
    return WAVE_MAPPER;  // выбранный отключён — берём тот, что по умолчанию
}

void wave_format(WAVEFORMATEX& format)
{
    format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = RATE * 2;
}

void run(Voice* state)
{
    int error = 0;
    OpusEncoder* encoder = opus_encoder_create(RATE, 1, OPUS_APPLICATION_VOIP, &error);
    if (encoder) {
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(24000));
        opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(5));
        opus_encoder_ctl(encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    }
    WAVEFORMATEX format;
    wave_format(format);
    HANDLE in_event = CreateEventW(nullptr, FALSE, FALSE, nullptr), out_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT out = nullptr;
    waveOutOpen(&out, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(out_event), 0, CALLBACK_EVENT);
    std::vector<int16_t> out_data(static_cast<size_t>(OUT_BUFFERS) * FRAME), in_data(static_cast<size_t>(IN_BUFFERS) * FRAME);
    WAVEHDR out_headers[OUT_BUFFERS]{}, in_headers[IN_BUFFERS]{};
    for (int i = 0; out && i < OUT_BUFFERS; ++i) {
        out_headers[i].lpData = reinterpret_cast<LPSTR>(out_data.data() + i * FRAME);
        out_headers[i].dwBufferLength = FRAME * 2;
        waveOutPrepareHeader(out, &out_headers[i], sizeof(WAVEHDR));
        out_headers[i].dwFlags |= WHDR_DONE;  // свободен: заполняется в цикле
    }
    HWAVEIN in = nullptr;
    UINT in_device = WAVE_MAPPER;
    uint16_t seq = 0;
    std::map<uint16_t, Speaker> speakers;
    std::vector<int32_t> mix(FRAME);
    std::vector<int16_t> decoded(FRAME * 6);
    unsigned char packet[400];

    auto close_mic = [&] {
        if (!in) return;
        waveInReset(in);
        for (auto& header : in_headers) waveInUnprepareHeader(in, &header, sizeof(WAVEHDR));
        waveInClose(in);
        in = nullptr;
        state->sending = false;
    };
    while (!state->quit) {
        HANDLE events[2] = {in_event, out_event};
        WaitForMultipleObjects(2, events, FALSE, 10);
        coop::Lobby* lobby;
        std::string nick;
        {
            std::lock_guard<std::mutex> guard(state->lock);
            lobby = state->lobby;
            nick = state->nick;
        }
        // Микрофон: открыт, только пока держат клавишу.
        if (state->talking && !in && encoder && !state->mic_failed) {
            in_device = input_device();
            if (waveInOpen(&in, in_device, &format, reinterpret_cast<DWORD_PTR>(in_event), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
                in = nullptr;
                state->mic_failed = true;
            } else {
                for (int i = 0; i < IN_BUFFERS; ++i) {
                    in_headers[i] = {};
                    in_headers[i].lpData = reinterpret_cast<LPSTR>(in_data.data() + i * FRAME);
                    in_headers[i].dwBufferLength = FRAME * 2;
                    waveInPrepareHeader(in, &in_headers[i], sizeof(WAVEHDR));
                    waveInAddBuffer(in, &in_headers[i], sizeof(WAVEHDR));
                }
                waveInStart(in);
                state->sending = true;
            }
        } else if (!state->talking && in) {
            close_mic();
        }
        if (in) {
            for (auto& header : in_headers) {
                if (!(header.dwFlags & WHDR_DONE)) continue;
                if (header.dwBytesRecorded == FRAME * 2 && lobby) {
                    if (const int gain = input_gain; gain != 100) {
                        auto* samples = reinterpret_cast<int16_t*>(header.lpData);
                        for (int i = 0; i < FRAME; ++i) samples[i] = static_cast<int16_t>(std::clamp(samples[i] * gain / 100, -32768, 32767));
                    }
                    const int size = opus_encode(encoder, reinterpret_cast<const opus_int16*>(header.lpData), FRAME, packet, sizeof packet);
                    if (size > 0) lobby->send_voice(seq++, nick, std::string(reinterpret_cast<char*>(packet), static_cast<size_t>(size)));
                }
                header.dwFlags &= ~WHDR_DONE;
                header.dwBytesRecorded = 0;
                waveInAddBuffer(in, &header, sizeof(WAVEHDR));
            }
        }
        // Пришедший голос: декодер на каждого говорящего, потерянные кадры восполняет Opus.
        const ULONGLONG now = GetTickCount64();
        if (lobby) {
            for (auto& incoming : lobby->take_voice()) {
                auto& speaker = speakers[incoming.speaker];
                if (!speaker.decoder) {
                    speaker.decoder = opus_decoder_create(RATE, 1, &error);
                    if (!speaker.decoder) { speakers.erase(incoming.speaker); continue; }
                } else {
                    const auto ahead = static_cast<uint16_t>(incoming.seq - speaker.seq);
                    if (ahead == 0 || ahead > 0x8000) continue;  // повтор или опоздавший кадр
                    for (int lost = 1; lost < ahead && lost <= 3; ++lost) {
                        const auto* data = lost == ahead - 1 ? reinterpret_cast<const unsigned char*>(incoming.frame.data()) : nullptr;
                        const int got = opus_decode(speaker.decoder, data, data ? static_cast<opus_int32>(incoming.frame.size()) : 0,
                            decoded.data(), FRAME, data ? 1 : 0);
                        if (got > 0) speaker.pcm.insert(speaker.pcm.end(), decoded.begin(), decoded.begin() + got);
                    }
                }
                speaker.seq = incoming.seq;
                speaker.nick = incoming.nick;
                speaker.heard = now;
                const int got = opus_decode(speaker.decoder, reinterpret_cast<const unsigned char*>(incoming.frame.data()),
                    static_cast<opus_int32>(incoming.frame.size()), decoded.data(), static_cast<int>(decoded.size()), 0);
                if (got > 0) speaker.pcm.insert(speaker.pcm.end(), decoded.begin(), decoded.begin() + got);
                // Отстали (накопилось больше 240 мс) — догоняем, иначе задержка будет только расти.
                while (speaker.pcm.size() > static_cast<size_t>(KEEP_FRAMES) * FRAME) speaker.pcm.erase(speaker.pcm.begin(), speaker.pcm.begin() + FRAME);
            }
        }
        // Воспроизведение: всегда три буфера по 20 мс в очереди (тишина, когда никто не говорит).
        if (out) {
            for (auto& header : out_headers) {
                if (!(header.dwFlags & WHDR_DONE)) continue;
                std::fill(mix.begin(), mix.end(), 0);
                for (auto& [id, speaker] : speakers) {
                    if (!speaker.playing && speaker.pcm.size() >= static_cast<size_t>(START_FRAMES) * FRAME) speaker.playing = true;
                    if (!speaker.playing) continue;
                    const size_t take = std::min<size_t>(FRAME, speaker.pcm.size());
                    for (size_t i = 0; i < take; ++i) mix[i] += speaker.pcm[i];
                    speaker.pcm.erase(speaker.pcm.begin(), speaker.pcm.begin() + static_cast<std::ptrdiff_t>(take));
                    if (speaker.pcm.empty()) speaker.playing = false;  // кончился запас — ждём новый
                }
                const int volume = state->volume;
                auto* samples = reinterpret_cast<int16_t*>(header.lpData);
                for (int i = 0; i < FRAME; ++i) samples[i] = static_cast<int16_t>(std::clamp(mix[i] * volume / 100, -32768, 32767));
                header.dwFlags &= ~WHDR_DONE;
                waveOutWrite(out, &header, sizeof(WAVEHDR));
            }
        }
        for (auto it = speakers.begin(); it != speakers.end();) {
            if (now - it->second.heard > SPEAKER_IDLE_MS && it->second.pcm.empty()) {
                opus_decoder_destroy(it->second.decoder);
                it = speakers.erase(it);
            } else ++it;
        }
        {
            std::lock_guard<std::mutex> guard(state->lock);
            state->heard.clear();
            for (const auto& [id, speaker] : speakers) state->heard.emplace_back(speaker.nick, speaker.heard);
        }
    }
    close_mic();
    if (out) {
        waveOutReset(out);
        for (auto& header : out_headers) waveOutUnprepareHeader(out, &header, sizeof(WAVEHDR));
        waveOutClose(out);
    }
    for (auto& [id, speaker] : speakers) opus_decoder_destroy(speaker.decoder);
    if (encoder) opus_encoder_destroy(encoder);
    CloseHandle(in_event);
    CloseHandle(out_event);
}
int volume_percent = 100;
}  // namespace

void voice_input(const std::string& device, int gain)
{
    std::lock_guard<std::mutex> guard(input_lock);
    input_name = device;
    input_gain = gain;
}

void voice_volume(int percent)
{
    volume_percent = percent;
    if (voice) voice->volume = percent;
}

void voice_tick(coop::Lobby& lobby, bool enabled, bool can_talk, int key, const std::string& nick)
{
#if defined(THEVILD_TESTING)
    (void)lobby;
    (void)enabled;
    (void)can_talk;
    (void)key;
    (void)nick;
#else
    if (!enabled || lobby.state() == coop::LobbyState::Off) {
        voice_stop();
        return;
    }
    if (!voice) {
        voice = new Voice;
        voice->volume = volume_percent;
        voice->lobby = &lobby;
        voice->thread = std::thread(run, voice);
    }
    {
        std::lock_guard<std::mutex> guard(voice->lock);
        voice->lobby = &lobby;
        voice->nick = nick;
    }
    // Клавиша голоса — только для голоса: игра её не видит (K у неё опускала камеру).
    input_hide_key(key);
    const bool held = can_talk && key_down(key) && !menu_open();
    if (held && !voice->talking && voice->mic_failed) {
        voice->mic_failed = false;  // попробовать снова при следующем нажатии
        notice("Microphone unavailable: check Windows Settings → Privacy → Microphone");
    }
    voice->talking = held;
#endif
}


bool voice_ready() { return voice != nullptr && !voice->mic_failed; }
bool voice_sending() { return voice && voice->sending; }
bool voice_speaking(const std::string& nick)
{
    if (!voice || nick.empty()) return false;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> guard(voice->lock);
    for (const auto& [name, heard] : voice->heard)
        if (name == nick && now - heard < SHOWN_MS) return true;
    return false;
}
void draw_mic(float x, float y, float h, float aspect, uint32_t color, bool muted)
{
    // Капсула, дуга-подставка и ножка; в пикселях значок квадратный, поэтому ширина умножается на aspect.
    const float w = h * aspect, line = h * .09f;
    const float cx = x + w * .5f, body_w = w * .36f, body_h = h * .58f;
    const float cap = body_w / aspect;  // круг диаметром body_w: в долях высоты экрана это body_w / aspect
    drawEllipse(cx - body_w * .5f, y, body_w, cap, 0, color, TRUE);
    drawRect(cx - body_w * .5f, y + cap * .5f, body_w, body_h - cap, color);
    drawEllipse(cx - body_w * .5f, y + body_h - cap, body_w, cap, 0, color, TRUE);
    // Дуга: полукруг снизу капсулы отрезками.
    const float arc_w = w * .62f, arc_h = h * .30f, top = y + h * .36f;
    float px = cx - arc_w * .5f, py = top;
    for (int i = 1; i <= 8; ++i) {
        const float a = 3.14159265f * static_cast<float>(i) / 8.f;
        const float nx = cx - std::cos(a) * arc_w * .5f, ny = top + std::sin(a) * arc_h;
        drawLine(px, py, nx, ny, line, color);
        px = nx, py = ny;
    }
    drawLine(cx, top + arc_h, cx, y + h * .9f, line, color);
    drawLine(cx - w * .2f, y + h * .92f, cx + w * .2f, y + h * .92f, line, color);
    if (muted) drawLine(x + w * .12f, y + h * .08f, x + w * .88f, y + h * .95f, line * 1.2f, 0xFF5A5AFF);
}

void voice_stop()
{
#if !defined(THEVILD_TESTING)
    input_hide_key(0);
#endif
    if (!voice) return;
    voice->quit = true;
    if (voice->thread.joinable()) voice->thread.join();
    delete voice;
    voice = nullptr;
}
}  // namespace tv
