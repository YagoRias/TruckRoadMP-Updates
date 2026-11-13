#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>

#include <winsock2.h>
#include <windows.h>
#include <mmsystem.h>

namespace TruckRoad {

class NetworkClient;

class VoiceEngine {
public:
    static VoiceEngine& get();

    bool initialize(NetworkClient* net = nullptr);
    void shutdown();

    void set_network_client(NetworkClient* net) { m_net = net; }
    void set_typing_in_chat(bool typing) { m_typing_in_chat.store(typing); }
    void set_volumes(float master_vol, float voice_vol);
    void set_master_volume(float vol) { m_master_volume.store(std::clamp(vol, 0.0f, 100.0f)); }
    float get_master_volume() const { return m_master_volume.load(); }
    void set_voice_volume(float vol) { m_voice_volume.store(std::clamp(vol, 0.0f, 200.0f)); }
    float get_voice_volume() const { return m_voice_volume.load(); }
    void set_mic_gain(float gain) { m_mic_gain.store(std::clamp(gain, 0.0f, 200.0f)); }
    float get_mic_gain() const { return m_mic_gain.load(); }
    void set_mic_muted(bool muted) { m_mic_muted.store(muted); }
    bool is_mic_muted() const { return m_mic_muted.load(); }
    void set_voice_muted(bool muted) { m_voice_muted.store(muted); }
    bool is_voice_muted() const { return m_voice_muted.load(); }
    void set_mic_test(bool test) { m_mic_test.store(test); }
    bool is_mic_test() const { return m_mic_test.load(); }
    void set_cb_channel(uint8_t ch) { m_cb_channel.store(ch < 1 ? 1 : (ch > 40 ? 40 : ch)); }
    uint8_t get_cb_channel() const { return m_cb_channel.load(); }

    void set_player_volume(uint32_t player_id, float volume);
    float get_player_volume(uint32_t player_id) const;
    void set_player_muted(uint32_t player_id, bool muted);
    bool is_player_muted(uint32_t player_id) const;

    void set_roger_beep(bool enabled) { m_roger_beep_enabled.store(enabled); }
    bool get_roger_beep() const { return m_roger_beep_enabled.load(); }

    // Audio Playback with distance attenuation and cutoff
    void play_voice(uint32_t sender_id, const uint8_t* audio_data, uint16_t len, float distance_m = 0.0f);

    // CB Radio Sound Effect (Transmission start & end squelch/roger beeps)
    void radioBeepEffect(bool start);

    // Live status queries for DirectX 11 UI Overlay
    bool is_transmitting() const { return m_is_transmitting.load(); }
    float get_transmit_level() const { return m_transmit_level.load(); }

    /// True while the push-to-talk key is held, independent of the microphone
    /// state. The overlay uses this so the "you are talking" badge is shown even
    /// when no microphone could be opened.
    bool is_ptt_active() const { return m_ptt_active.load(); }

    bool is_receiving() const;
    uint32_t get_active_speaker_id() const;
    float get_receive_level() const { return m_receive_level.load(); }

    // Microphone device enumeration & live device switching
    struct AudioDeviceDesc {
        int id = -1; // -1 = WAVE_MAPPER (Varsayılan Sistem Mikrofonu)
        std::string name;
    };

    std::vector<AudioDeviceDesc> get_input_devices();
    bool set_input_device(int device_id);
    int get_current_input_device() const { return m_selected_device_id.load(); }
    void simulate_speaker_pulse(uint32_t speaker_id, uint32_t duration_ms = 3000);

    bool is_player_speaking(uint32_t player_id) const;

    /// All players that are currently speaking (voice activity within the last 350 ms).
    std::vector<uint32_t> get_active_speakers() const;

    /// Marks a remote player as "currently talking". Called when a voice packet
    /// arrives so the overlay shows the speaker even when the audio itself is
    /// attenuated to silence (distance / muted player).
    void notify_speaker_activity(uint32_t player_id);

private:
    VoiceEngine();
    ~VoiceEngine();

    void capture_thread_func();
    void ptt_thread_func();
    void play_pcm_raw(const int16_t* samples, size_t count);
    void generate_beeps();

    NetworkClient* m_net = nullptr;
    std::atomic<bool> m_initialized{false};
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_mic_available{false};
    std::atomic<bool> m_playback_available{false};
    std::atomic<bool> m_typing_in_chat{false};
    std::atomic<bool> m_is_transmitting{false};
    std::atomic<bool> m_ptt_active{false};
    std::atomic<float> m_transmit_level{0.0f};
    std::atomic<float> m_receive_level{0.0f};

    std::atomic<float> m_master_volume{80.0f};
    std::atomic<float> m_voice_volume{100.0f};
    std::atomic<float> m_mic_gain{100.0f};
    std::atomic<bool> m_mic_muted{false};
    std::atomic<bool> m_voice_muted{false};
    std::atomic<bool> m_mic_test{false};
    std::atomic<uint8_t> m_cb_channel{19};
    std::atomic<bool> m_roger_beep_enabled{true};

    // Per-player audio configuration
    mutable std::mutex m_player_audio_mutex;
    std::unordered_map<uint32_t, float> m_player_volumes;
    std::unordered_set<uint32_t> m_muted_players;

    // waveIn audio capture (16kHz 16-bit mono PCM)
    HWAVEIN m_hWaveIn = nullptr;
    HANDLE m_hWaveInEvent = nullptr;
    std::thread m_capture_thread;
    std::thread m_ptt_thread;

    static constexpr size_t CAPTURE_BUFFERS = 4;
    static constexpr size_t CHUNK_SAMPLES = 480; // 30ms @ 16kHz
    static constexpr size_t CHUNK_BYTES = CHUNK_SAMPLES * sizeof(int16_t); // 960 bytes

    WAVEHDR m_inHeaders[CAPTURE_BUFFERS]{};
    int16_t m_inBuffers[CAPTURE_BUFFERS][CHUNK_SAMPLES]{};

    // waveOut audio playback
    HWAVEOUT m_hWaveOut = nullptr;
    HANDLE m_hWaveOutEvent = nullptr;

    static constexpr size_t PLAYBACK_BUFFERS = 16;
    WAVEHDR m_outHeaders[PLAYBACK_BUFFERS]{};
    int16_t m_outBuffers[PLAYBACK_BUFFERS][CHUNK_SAMPLES]{};
    size_t m_outBufferIndex = 0;
    std::mutex m_play_mutex;

    // Speaker tracking
    mutable std::mutex m_speakers_mutex;
    std::unordered_map<uint32_t, uint64_t> m_speaker_ticks;
    std::atomic<uint32_t> m_last_speaker_id{0};
    std::atomic<uint64_t> m_last_speaker_tick{0};

    // Pre-synthesized Roger Beep sounds
    std::vector<int16_t> m_start_beep;
    std::vector<int16_t> m_end_beep;

    // Device selection & capture protection
    std::atomic<int> m_selected_device_id{-1};
    mutable std::mutex m_capture_mutex;
    std::atomic<uint64_t> m_simulated_pulse_until{0};
    std::atomic<uint32_t> m_simulated_pulse_id{0};
};

} // namespace TruckRoad
