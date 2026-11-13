#include "voice_chat.hpp"
#include "net_client.hpp"
#include "protocol.hpp"

#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <iostream>

namespace TruckRoad {

static constexpr double PI = 3.14159265358979323846;

VoiceEngine& VoiceEngine::get() {
    static VoiceEngine instance;
    return instance;
}

VoiceEngine::VoiceEngine() {
    generate_beeps();
}

VoiceEngine::~VoiceEngine() {
    shutdown();
}

static bool LoadWavPCM16(const std::string& path, std::vector<int16_t>& out_samples, uint32_t target_rate = 16000) {
    FILE* fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp) return false;

    char header[44];
    if (fread(header, 1, 44, fp) < 44) {
        fclose(fp);
        return false;
    }

    if (memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0) {
        fclose(fp);
        return false;
    }

    uint16_t channels = *reinterpret_cast<uint16_t*>(header + 22);
    uint32_t sample_rate = *reinterpret_cast<uint32_t*>(header + 24);
    uint16_t bits_per_sample = *reinterpret_cast<uint16_t*>(header + 34);

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 44, SEEK_SET);

    size_t data_bytes = static_cast<size_t>(fsize - 44);
    if (data_bytes == 0 || bits_per_sample != 16) {
        fclose(fp);
        return false;
    }

    std::vector<int16_t> raw(data_bytes / sizeof(int16_t));
    size_t read_cnt = fread(raw.data(), sizeof(int16_t), raw.size(), fp);
    fclose(fp);
    raw.resize(read_cnt);

    if (channels == 2) {
        std::vector<int16_t> mono(raw.size() / 2);
        for (size_t i = 0; i < mono.size(); ++i) {
            mono[i] = static_cast<int16_t>((raw[i * 2] + raw[i * 2 + 1]) / 2);
        }
        raw = std::move(mono);
    }

    if (sample_rate != target_rate && sample_rate > 0) {
        size_t new_size = static_cast<size_t>(raw.size() * (static_cast<double>(target_rate) / sample_rate));
        out_samples.resize(new_size);
        for (size_t i = 0; i < new_size; ++i) {
            double src_idx = i * (static_cast<double>(sample_rate) / target_rate);
            size_t idx = static_cast<size_t>(src_idx);
            if (idx < raw.size()) {
                out_samples[i] = raw[idx];
            }
        }
    } else {
        out_samples = std::move(raw);
    }

    return !out_samples.empty();
}

void VoiceEngine::generate_beeps() {
    // 1. Try loading authentic radio WAV files from disk
    const std::vector<std::string> search_dirs = {
        "assets/sounds/",
        "bin/assets/sounds/",
        "../assets/sounds/",
        "launcher-dist/resources/app/src/assets/sounds/"
    };

    bool start_loaded = false;
    bool end_loaded = false;

    for (const auto& dir : search_dirs) {
        if (!start_loaded && LoadWavPCM16(dir + "radio_start.wav", m_start_beep, 16000)) {
            start_loaded = true;
        }
        if (!end_loaded && LoadWavPCM16(dir + "radio_end.wav", m_end_beep, 16000)) {
            end_loaded = true;
        }
        if (start_loaded && end_loaded) break;
    }

    // 2. Fallback to synthesized acoustic tones if audio files are absent
    if (!start_loaded) {
        size_t start_samples = static_cast<size_t>(16000 * 0.060);
        m_start_beep.resize(start_samples);
        for (size_t i = 0; i < start_samples; ++i) {
            double t = static_cast<double>(i) / 16000.0;
            double env = 1.0;
            if (t < 0.005) env = t / 0.005;
            else if (t > 0.050) env = (0.060 - t) / 0.010;

            double tone = std::sin(2.0 * PI * 1050.0 * t);
            double squelch_noise = ((std::rand() % 2000) / 1000.0 - 1.0) * (t < 0.012 ? 0.22 : 0.0);
            int32_t val = static_cast<int32_t>((tone * 0.55 + squelch_noise) * env * 22000.0);
            m_start_beep[i] = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        }
    }

    if (!end_loaded) {
        size_t end_samples = static_cast<size_t>(16000 * 0.110);
        m_end_beep.resize(end_samples);
        for (size_t i = 0; i < end_samples; ++i) {
            double t = static_cast<double>(i) / 16000.0;
            double freq = (t < 0.045) ? 1000.0 : 1350.0;
            double env = 1.0;
            if (t < 0.005) env = t / 0.005;
            else if (t > 0.035 && t < 0.045) env = (0.045 - t) / 0.010;
            else if (t >= 0.045 && t < 0.050) env = (t - 0.045) / 0.005;
            else if (t > 0.085) env = (0.110 - t) / 0.025;

            double tone = std::sin(2.0 * PI * freq * t);
            int32_t val = static_cast<int32_t>(tone * env * 24000.0);
            m_end_beep[i] = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        }
    }
}

bool VoiceEngine::initialize(NetworkClient* net) {
    if (m_initialized.load()) {
        if (net) m_net = net;
        return true;
    }

    m_net = net;
    m_running.store(true);

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;                     // Mono
    wfx.nSamplesPerSec = 16000;            // 16 kHz
    wfx.wBitsPerSample = 16;               // 16-bit
    wfx.nBlockAlign = 2;                   // 1 ch * 2 bytes
    wfx.nAvgBytesPerSec = 32000;           // 16000 * 2
    wfx.cbSize = 0;

    // 1. Initialize waveOut (Speaker playback)
    m_hWaveOutEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    MMRESULT outRes = waveOutOpen(&m_hWaveOut, WAVE_MAPPER, &wfx, (DWORD_PTR)m_hWaveOutEvent, 0, CALLBACK_EVENT);
    if (outRes == MMSYSERR_NOERROR && m_hWaveOut) {
        m_playback_available.store(true);
        for (size_t i = 0; i < PLAYBACK_BUFFERS; ++i) {
            ZeroMemory(&m_outHeaders[i], sizeof(WAVEHDR));
        }
    } else {
        m_playback_available.store(false);
    }

    // 2. Initialize waveIn (Microphone capture)
    m_hWaveInEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    set_input_device(m_selected_device_id.load());
    if (m_hWaveIn) {
        m_capture_thread = std::thread(&VoiceEngine::capture_thread_func, this);
    }

    // 3. Push-to-talk watcher.
    //    The overlay has to show "you are talking" even when no microphone could
    //    be opened (no device, exclusive access, ...) - therefore the key state is
    //    tracked by its own thread that never depends on the audio capture path.
    m_ptt_thread = std::thread(&VoiceEngine::ptt_thread_func, this);

    m_initialized.store(true);
    return true;
}

std::vector<VoiceEngine::AudioDeviceDesc> VoiceEngine::get_input_devices() {
    std::vector<AudioDeviceDesc> devices;
    devices.push_back({ -1, "Varsayilan Mikrofon (WAVE_MAPPER)" });

    UINT numDevs = waveInGetNumDevs();
    for (UINT i = 0; i < numDevs; ++i) {
        WAVEINCAPSW caps{};
        if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            char utf8_name[MAXPNAMELEN * 3] = {0};
            WideCharToMultiByte(CP_UTF8, 0, caps.szPname, -1, utf8_name, sizeof(utf8_name), NULL, NULL);
            std::string name_str = (utf8_name[0] != '\0') ? utf8_name : ("Mikrofon " + std::to_string(i + 1));
            devices.push_back({ static_cast<int>(i), name_str });
        }
    }
    return devices;
}

bool VoiceEngine::set_input_device(int device_id) {
    std::lock_guard<std::mutex> lock(m_capture_mutex);

    if (m_hWaveIn) {
        waveInStop(m_hWaveIn);
        waveInReset(m_hWaveIn);
        for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
            if (m_inHeaders[i].dwFlags & WHDR_PREPARED) {
                waveInUnprepareHeader(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
            }
        }
        waveInClose(m_hWaveIn);
        m_hWaveIn = nullptr;
    }

    m_selected_device_id.store(device_id);

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;                     // Mono
    wfx.nSamplesPerSec = 16000;            // 16 kHz
    wfx.wBitsPerSample = 16;               // 16-bit
    wfx.nBlockAlign = 2;                   // 1 ch * 2 bytes
    wfx.nAvgBytesPerSec = 32000;           // 16000 * 2
    wfx.cbSize = 0;

    UINT uDevId = (device_id < 0) ? WAVE_MAPPER : static_cast<UINT>(device_id);
    MMRESULT inRes = waveInOpen(&m_hWaveIn, uDevId, &wfx, (DWORD_PTR)m_hWaveInEvent, 0, CALLBACK_EVENT);
    if ((inRes != MMSYSERR_NOERROR || !m_hWaveIn) && uDevId != WAVE_MAPPER) {
        m_selected_device_id.store(-1);
        inRes = waveInOpen(&m_hWaveIn, WAVE_MAPPER, &wfx, (DWORD_PTR)m_hWaveInEvent, 0, CALLBACK_EVENT);
    }

    if (inRes == MMSYSERR_NOERROR && m_hWaveIn) {
        m_mic_available.store(true);
        for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
            ZeroMemory(&m_inHeaders[i], sizeof(WAVEHDR));
            m_inHeaders[i].lpData = reinterpret_cast<LPSTR>(m_inBuffers[i]);
            m_inHeaders[i].dwBufferLength = static_cast<DWORD>(CHUNK_BYTES);
            waveInPrepareHeader(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
            waveInAddBuffer(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
        }
        waveInStart(m_hWaveIn);

        if (m_initialized.load() && !m_capture_thread.joinable() && m_running.load()) {
            m_capture_thread = std::thread(&VoiceEngine::capture_thread_func, this);
        }
        return true;
    } else {
        m_mic_available.store(false);
        return false;
    }
}

void VoiceEngine::shutdown() {
    if (!m_initialized.load()) return;
    m_running.store(false);

    if (m_hWaveInEvent) SetEvent(m_hWaveInEvent);
    if (m_hWaveOutEvent) SetEvent(m_hWaveOutEvent);

    if (m_capture_thread.joinable()) {
        m_capture_thread.join();
    }

    if (m_ptt_thread.joinable()) {
        m_ptt_thread.join();
    }
    m_is_transmitting.store(false);
    m_ptt_active.store(false);

    {
        std::lock_guard<std::mutex> lock(m_capture_mutex);
        if (m_hWaveIn) {
            waveInStop(m_hWaveIn);
            waveInReset(m_hWaveIn);
            for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
                if (m_inHeaders[i].dwFlags & WHDR_PREPARED) {
                    waveInUnprepareHeader(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
                }
            }
            waveInClose(m_hWaveIn);
            m_hWaveIn = nullptr;
        }
    }

    if (m_hWaveOut) {
        waveOutReset(m_hWaveOut);
        for (size_t i = 0; i < PLAYBACK_BUFFERS; ++i) {
            if (m_outHeaders[i].dwFlags & WHDR_PREPARED) {
                waveOutUnprepareHeader(m_hWaveOut, &m_outHeaders[i], sizeof(WAVEHDR));
            }
        }
        waveOutClose(m_hWaveOut);
        m_hWaveOut = nullptr;
    }

    if (m_hWaveInEvent) {
        CloseHandle(m_hWaveInEvent);
        m_hWaveInEvent = nullptr;
    }
    if (m_hWaveOutEvent) {
        CloseHandle(m_hWaveOutEvent);
        m_hWaveOutEvent = nullptr;
    }

    m_initialized.store(false);
}

void VoiceEngine::set_volumes(float master_vol, float voice_vol) {
    m_master_volume.store(std::clamp(master_vol, 0.0f, 100.0f));
    m_voice_volume.store(std::clamp(voice_vol, 0.0f, 200.0f));
}

void VoiceEngine::set_player_volume(uint32_t player_id, float volume) {
    std::lock_guard<std::mutex> lock(m_player_audio_mutex);
    m_player_volumes[player_id] = std::clamp(volume, 0.0f, 2.0f);
}

float VoiceEngine::get_player_volume(uint32_t player_id) const {
    std::lock_guard<std::mutex> lock(m_player_audio_mutex);
    auto it = m_player_volumes.find(player_id);
    if (it != m_player_volumes.end()) {
        return it->second;
    }
    return 1.0f;
}

void VoiceEngine::set_player_muted(uint32_t player_id, bool muted) {
    std::lock_guard<std::mutex> lock(m_player_audio_mutex);
    if (muted) {
        m_muted_players.insert(player_id);
    } else {
        m_muted_players.erase(player_id);
    }
}

bool VoiceEngine::is_player_muted(uint32_t player_id) const {
    std::lock_guard<std::mutex> lock(m_player_audio_mutex);
    return m_muted_players.find(player_id) != m_muted_players.end();
}

void VoiceEngine::capture_thread_func() {
    while (m_running.load()) {
        WaitForSingleObject(m_hWaveInEvent, 30);
        if (!m_running.load()) break;

        // Push-To-Talk state is owned by the dedicated PTT thread, so the capture
        // path only has to consume it. That keeps the overlay working even when
        // the microphone could not be opened at all.
        const bool mic_testing = m_mic_test.load();
        const bool can_speak = m_ptt_active.load();

        {
            std::lock_guard<std::mutex> lock(m_capture_mutex);
            if (!m_hWaveIn) continue;

            for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
                if (m_inHeaders[i].dwFlags & WHDR_DONE) {
                    if (m_inHeaders[i].dwBytesRecorded > 0) {
                        const int16_t* samples = m_inBuffers[i];
                        size_t sample_cnt = m_inHeaders[i].dwBytesRecorded / sizeof(int16_t);
                        float gain_factor = m_mic_gain.load() / 100.0f; // 100% = 1.0, 200% = 2.0

                        // Compute live RMS energy for audio visualizer
                        float sum = 0.0f;
                        for (size_t s = 0; s < sample_cnt; ++s) {
                            float v = (samples[s] / 32768.0f) * gain_factor;
                            sum += v * v;
                        }
                        float rms = std::sqrt(sum / (sample_cnt > 0 ? sample_cnt : 1));
                        if (can_speak || mic_testing) {
                            m_transmit_level.store((std::min)(1.0f, rms * 5.0f));
                        } else {
                            m_transmit_level.store(0.0f);
                        }

                        // Send voice data chunk to server if transmitting
                        if (can_speak) {
                            int16_t gained_samples[CHUNK_SAMPLES];
                            size_t to_send = (std::min)(sample_cnt, CHUNK_SAMPLES);
                            for (size_t s = 0; s < to_send; ++s) {
                                int32_t val = static_cast<int32_t>(samples[s] * gain_factor);
                                gained_samples[s] = static_cast<int16_t>(std::clamp(val, -32768, 32767));
                            }

                            if (m_net && m_net->is_connected()) {
                                m_net->send_voice(
                                    reinterpret_cast<const uint8_t*>(gained_samples),
                                    static_cast<uint16_t>(to_send * sizeof(int16_t))
                                );
                            }
                        }
                    }

                    // Recycle buffer back into waveIn queue
                    waveInUnprepareHeader(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
                    m_inHeaders[i].dwBufferLength = static_cast<DWORD>(CHUNK_BYTES);
                    m_inHeaders[i].dwBytesRecorded = 0;
                    m_inHeaders[i].dwFlags = 0;
                    waveInPrepareHeader(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
                    waveInAddBuffer(m_hWaveIn, &m_inHeaders[i], sizeof(WAVEHDR));
                }
            }
        }

        // NOTE: the speaker bookkeeping (simulated pulse + expiry) lives in the
        //       PTT thread, because that thread runs even when no microphone
        //       could be opened.
    }
}

// ---------------------------------------------------------------------------
// Push-to-talk watcher.
//
// Runs independently of the audio capture so the overlay always knows whether
// the radio key is being held:
//   * foreground check  -> only while the game window has the focus
//   * X / V key         -> the radio key
//   * chat input        -> typing in the chat box must not transmit
//   * microphone mute   -> the user muted the mic in the mod settings
// ---------------------------------------------------------------------------
void VoiceEngine::ptt_thread_func() {
    bool was_transmitting = false;

    while (m_running.load()) {
        // 16 ms polling -> the badge reacts immediately, the CPU cost is negligible.
        Sleep(16);

        bool is_foreground = false;
        HWND fg = GetForegroundWindow();
        if (fg) {
            DWORD fg_pid = 0;
            GetWindowThreadProcessId(fg, &fg_pid);
            if (fg_pid == GetCurrentProcessId()) {
                is_foreground = true;
            }
        }

        const bool mic_muted = m_mic_muted.load();
        const bool key_down = (GetAsyncKeyState('X') & 0x8000) != 0 ||
                              (GetAsyncKeyState('V') & 0x8000) != 0;
        const bool can_speak = is_foreground && key_down &&
                               !m_typing_in_chat.load() && !mic_muted;

        m_ptt_active.store(can_speak);

        if (can_speak && !was_transmitting) {
            was_transmitting = true;
            m_is_transmitting.store(true);
            if (m_roger_beep_enabled.load()) {
                radioBeepEffect(true);
            }
        } else if (!can_speak && was_transmitting) {
            was_transmitting = false;
            m_is_transmitting.store(false);
            if (!m_mic_test.load()) {
                m_transmit_level.store(0.0f);
            }
            if (m_roger_beep_enabled.load()) {
                radioBeepEffect(false);
            }
        }

        const uint64_t now_tick = GetTickCount64();

        // Handle simulated speaker pulse (e.g. Test Bot CB voice test)
        const uint64_t sim_until = m_simulated_pulse_until.load();
        if (now_tick < sim_until) {
            const uint32_t sim_id = m_simulated_pulse_id.load();
            {
                std::lock_guard<std::mutex> lock(m_speakers_mutex);
                m_speaker_ticks[sim_id] = now_tick;
            }
            m_last_speaker_id.store(sim_id);
            m_last_speaker_tick.store(now_tick);
            m_receive_level.store(0.65f + ((now_tick % 100) / 330.0f));
        }

        // Expire the speaker list and play the "over" roger beep.
        {
            std::lock_guard<std::mutex> lock(m_speakers_mutex);
            for (auto it = m_speaker_ticks.begin(); it != m_speaker_ticks.end();) {
                const uint64_t elapsed = now_tick - it->second;
                if (elapsed >= 350 && elapsed < 700) {
                    if (m_roger_beep_enabled.load()) {
                        radioBeepEffect(false);
                    }
                    it = m_speaker_ticks.erase(it);
                } else if (elapsed >= 700) {
                    it = m_speaker_ticks.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

    m_is_transmitting.store(false);
    m_ptt_active.store(false);
}

void VoiceEngine::notify_speaker_activity(uint32_t player_id) {
    if (player_id == 0) return;
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_speakers_mutex);
        m_speaker_ticks[player_id] = now;
    }
    m_last_speaker_id.store(player_id);
    m_last_speaker_tick.store(now);
}

void VoiceEngine::play_voice(uint32_t sender_id, const uint8_t* audio_data, uint16_t len, float distance_m) {
    if (!m_playback_available.load() || !m_hWaveOut || !audio_data || len == 0) return;

    if (m_voice_muted.load()) return;
    if (is_player_muted(sender_id)) return;

    // Strict 500m Isolation: Drivers beyond 500m cannot be heard at all
    if (distance_m > 500.0f) {
        return;
    }

    // Realistic CB Radio acoustic distance attenuation:
    // Full volume up to 50m, smooth attenuation down to 0 at 500m
    float dist_att = (distance_m <= 50.0f) ? 1.0f : (1.0f - (distance_m - 50.0f) / 450.0f);
    dist_att = std::clamp(dist_att, 0.0f, 1.0f);

    float player_gain = get_player_volume(sender_id);
    float vol = (m_voice_volume.load() / 100.0f) * (m_master_volume.load() / 100.0f) * player_gain * dist_att;

    if (vol <= 0.001f) {
        return; // Attenuated to silence, skip playback
    }

    uint64_t now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_speakers_mutex);
        m_speaker_ticks[sender_id] = now;
    }
    m_last_speaker_id.store(sender_id);
    m_last_speaker_tick.store(now);

    size_t samples_count = len / sizeof(int16_t);
    const int16_t* in_samples = reinterpret_cast<const int16_t*>(audio_data);
    float sum = 0.0f;

    std::lock_guard<std::mutex> lock(m_play_mutex);

    // Find next available playback buffer that is done playing or uninitialized
    size_t chosen = PLAYBACK_BUFFERS;
    for (size_t attempt = 0; attempt < PLAYBACK_BUFFERS; ++attempt) {
        size_t idx = (m_outBufferIndex + attempt) % PLAYBACK_BUFFERS;
        WAVEHDR& h = m_outHeaders[idx];
        if (!(h.dwFlags & WHDR_PREPARED) || (h.dwFlags & WHDR_DONE)) {
            chosen = idx;
            m_outBufferIndex = (idx + 1) % PLAYBACK_BUFFERS;
            break;
        }
    }
    if (chosen == PLAYBACK_BUFFERS) {
        return; // Driver playback queue saturated; safely skip frame to prevent audio corruption
    }

    WAVEHDR& hdr = m_outHeaders[chosen];
    int16_t* out_buf = m_outBuffers[chosen];

    if (hdr.dwFlags & WHDR_PREPARED) {
        waveOutUnprepareHeader(m_hWaveOut, &hdr, sizeof(WAVEHDR));
    }

    size_t to_copy = (std::min)(samples_count, CHUNK_SAMPLES);
    for (size_t i = 0; i < to_copy; ++i) {
        int32_t s = static_cast<int32_t>(in_samples[i] * vol);
        out_buf[i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));

        float norm = out_buf[i] / 32768.0f;
        sum += norm * norm;
    }

    float rms = std::sqrt(sum / (to_copy > 0 ? to_copy : 1));
    m_receive_level.store((std::min)(1.0f, rms * 5.0f));

    hdr.lpData = reinterpret_cast<LPSTR>(out_buf);
    hdr.dwBufferLength = static_cast<DWORD>(to_copy * sizeof(int16_t));
    hdr.dwFlags = 0;
    waveOutPrepareHeader(m_hWaveOut, &hdr, sizeof(WAVEHDR));
    waveOutWrite(m_hWaveOut, &hdr, sizeof(WAVEHDR));
}

void VoiceEngine::play_pcm_raw(const int16_t* samples, size_t count) {
    if (!m_playback_available.load() || !m_hWaveOut || !samples || count == 0) return;

    float vol = (m_master_volume.load() / 100.0f);
    vol = std::clamp(vol, 0.0f, 1.0f);

    size_t offset = 0;
    while (offset < count) {
        size_t chunk = (std::min)(count - offset, CHUNK_SAMPLES);

        std::lock_guard<std::mutex> lock(m_play_mutex);

        size_t chosen = PLAYBACK_BUFFERS;
        for (size_t attempt = 0; attempt < PLAYBACK_BUFFERS; ++attempt) {
            size_t idx = (m_outBufferIndex + attempt) % PLAYBACK_BUFFERS;
            WAVEHDR& h = m_outHeaders[idx];
            if (!(h.dwFlags & WHDR_PREPARED) || (h.dwFlags & WHDR_DONE)) {
                chosen = idx;
                m_outBufferIndex = (idx + 1) % PLAYBACK_BUFFERS;
                break;
            }
        }
        if (chosen == PLAYBACK_BUFFERS) {
            break;
        }

        WAVEHDR& hdr = m_outHeaders[chosen];
        int16_t* out_buf = m_outBuffers[chosen];

        if (hdr.dwFlags & WHDR_PREPARED) {
            waveOutUnprepareHeader(m_hWaveOut, &hdr, sizeof(WAVEHDR));
        }

        for (size_t i = 0; i < chunk; ++i) {
            int32_t s = static_cast<int32_t>(samples[offset + i] * vol);
            out_buf[i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
        }

        hdr.lpData = reinterpret_cast<LPSTR>(out_buf);
        hdr.dwBufferLength = static_cast<DWORD>(chunk * sizeof(int16_t));
        hdr.dwFlags = 0;
        waveOutPrepareHeader(m_hWaveOut, &hdr, sizeof(WAVEHDR));
        waveOutWrite(m_hWaveOut, &hdr, sizeof(WAVEHDR));

        offset += chunk;
    }
}

void VoiceEngine::radioBeepEffect(bool start) {
    if (start) {
        if (!m_start_beep.empty()) {
            play_pcm_raw(m_start_beep.data(), m_start_beep.size());
        }
    } else {
        if (!m_end_beep.empty()) {
            play_pcm_raw(m_end_beep.data(), m_end_beep.size());
        }
    }
}

void VoiceEngine::simulate_speaker_pulse(uint32_t speaker_id, uint32_t duration_ms) {
    if (m_roger_beep_enabled.load()) {
        radioBeepEffect(true);
    }
    // Synthesize a brief realistic CB voice static tone so user hears audio feedback in headphones
    std::vector<int16_t> static_burst(4800); // 300ms at 16kHz
    for (size_t i = 0; i < static_burst.size(); ++i) {
        double t = static_cast<double>(i) / 16000.0;
        double tone = std::sin(2.0 * PI * 480.0 * t) * 0.12 + std::sin(2.0 * PI * 800.0 * t) * 0.08;
        double noise = ((std::rand() % 2000) / 1000.0 - 1.0) * 0.06;
        static_burst[i] = static_cast<int16_t>((tone + noise) * 16000.0);
    }
    play_pcm_raw(static_burst.data(), static_burst.size());

    m_simulated_pulse_id.store(speaker_id);
    m_simulated_pulse_until.store(GetTickCount64() + duration_ms);
    m_last_speaker_id.store(speaker_id);
    m_last_speaker_tick.store(GetTickCount64());
    m_receive_level.store(0.85f);
}

bool VoiceEngine::is_receiving() const {
    uint64_t now_tick = GetTickCount64();
    if (now_tick < m_simulated_pulse_until.load()) return true;
    uint64_t last = m_last_speaker_tick.load();
    if (last == 0) return false;
    return (now_tick - last) < 350;
}

uint32_t VoiceEngine::get_active_speaker_id() const {
    if (!is_receiving()) return 0;
    return m_last_speaker_id.load();
}

bool VoiceEngine::is_player_speaking(uint32_t player_id) const {
    uint64_t now_tick = GetTickCount64();
    if (now_tick < m_simulated_pulse_until.load() && m_simulated_pulse_id.load() == player_id) {
        return true;
    }
    std::lock_guard<std::mutex> lock(m_speakers_mutex);
    auto it = m_speaker_ticks.find(player_id);
    if (it == m_speaker_ticks.end()) return false;
    return (now_tick - it->second) < 350;
}

std::vector<uint32_t> VoiceEngine::get_active_speakers() const {
    std::vector<uint32_t> speakers;
    uint64_t now_tick = GetTickCount64();

    if (now_tick < m_simulated_pulse_until.load()) {
        speakers.push_back(m_simulated_pulse_id.load());
        return speakers;
    }

    std::lock_guard<std::mutex> lock(m_speakers_mutex);
    for (const auto& entry : m_speaker_ticks) {
        if ((now_tick - entry.second) < 350) {
            speakers.push_back(entry.first);
        }
    }
    return speakers;
}

} // namespace TruckRoad
