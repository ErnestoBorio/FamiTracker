#include "stdafx.h"
#include "DirectSound.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static bool g_headlessAudioMode = false;

struct SDLChannelImpl {
    SDL_AudioStream *stream = nullptr;
    SDL_AudioDeviceID deviceId = 0;
    bool playing = false;
    bool headless = false;

    std::mutex mtx;
    std::condition_variable cv;
    bool closed = false;
    HANDLE interruptEvent = nullptr;

    unsigned int sampleRate = 44100;
    unsigned int sampleSize = 16;
    unsigned int channels = 1;
    unsigned int blockSize = 0;
    unsigned int blocks = 2;
    unsigned int maxQueuedBytes = 0;

    static void SDLCALL AudioStreamGetCallback(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount) {
        (void)stream;
        (void)additional_amount;
        (void)total_amount;
        auto *impl = static_cast<SDLChannelImpl *>(userdata);
        if (impl) {
            impl->cv.notify_one();
        }
    }
};

void DirectSoundSetHeadlessMode(bool headless) {
    g_headlessAudioMode = headless;
}

bool DirectSoundIsHeadlessMode() {
    return g_headlessAudioMode;
}

// ============================================================================
// CDSoundChannel
// ============================================================================
CDSoundChannel::CDSoundChannel()
    : m_pImpl(new SDLChannelImpl()),
      m_hNotification(nullptr),
      m_iSampleSize(16),
      m_iSampleRate(44100),
      m_iChannels(1),
      m_iBufferLength(40),
      m_iSoundBufferSize(0),
      m_iBlocks(2),
      m_iBlockSize(0) {}

CDSoundChannel::~CDSoundChannel() {
    Stop();
    if (m_pImpl) {
        {
            std::lock_guard<std::mutex> lock(m_pImpl->mtx);
            m_pImpl->closed = true;
        }
        m_pImpl->cv.notify_all();
        if (m_pImpl->stream) {
            SDL_SetAudioStreamGetCallback(m_pImpl->stream, nullptr, nullptr);
            SDL_DestroyAudioStream(m_pImpl->stream);
            m_pImpl->stream = nullptr;
        }
        delete m_pImpl;
        m_pImpl = nullptr;
    }
}

bool CDSoundChannel::Play() const {
    if (!m_pImpl) return false;
    m_pImpl->playing = true;
    if (m_pImpl->stream) {
        SDL_ResumeAudioStreamDevice(m_pImpl->stream);
    }
    return true;
}

bool CDSoundChannel::Stop() const {
    if (!m_pImpl) return false;
    m_pImpl->playing = false;
    if (m_pImpl->stream) {
        SDL_PauseAudioStreamDevice(m_pImpl->stream);
    }
    return true;
}

bool CDSoundChannel::IsPlaying() const {
    return m_pImpl ? m_pImpl->playing : false;
}

bool CDSoundChannel::ClearBuffer() {
    if (!m_pImpl) return false;
    if (m_pImpl->stream) {
        SDL_ClearAudioStream(m_pImpl->stream);
    }
    return true;
}

bool CDSoundChannel::WriteBuffer(char *pBuffer, unsigned int Bytes) {
    if (!m_pImpl || !pBuffer || Bytes == 0) return false;
    if (m_pImpl->headless || !m_pImpl->stream) {
        return true;
    }
    if (!m_pImpl->playing) {
        Play();
    }
    if (!SDL_PutAudioStreamData(m_pImpl->stream, pBuffer, static_cast<int>(Bytes))) {
        return false;
    }
    return true;
}

buffer_event_t CDSoundChannel::WaitForSyncEvent(DWORD dwTimeout) const {
    if (!m_pImpl) return BUFFER_TIMEOUT;

    // Check if interrupt event is already signaled
    if (m_hNotification && WaitForSingleObject(m_hNotification, 0) == WAIT_OBJECT_0) {
        return BUFFER_CUSTOM_EVENT;
    }

    if (m_pImpl->headless || !m_pImpl->stream) {
        // Pace at approximate block interval in headless mode, waking early on interrupt
        unsigned int bytesPerSec = std::max(1u, m_iSampleRate * (m_iSampleSize / 8) * m_iChannels);
        unsigned int blockMs = std::max(2u, (m_iBlockSize * 1000u) / bytesPerSec);
        if (m_hNotification && WaitForSingleObject(m_hNotification, blockMs) == WAIT_OBJECT_0) {
            return BUFFER_CUSTOM_EVENT;
        }
        if (!m_hNotification) {
            std::this_thread::sleep_for(std::chrono::milliseconds(blockMs));
        }
        return BUFFER_IN_SYNC;
    }

    const int maxQueued = static_cast<int>(m_pImpl->maxQueuedBytes);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(dwTimeout);

    while (true) {
        if (m_pImpl->closed) {
            return BUFFER_CUSTOM_EVENT;
        }
        if (m_hNotification && WaitForSingleObject(m_hNotification, 0) == WAIT_OBJECT_0) {
            return BUFFER_CUSTOM_EVENT;
        }

        int queued = SDL_GetAudioStreamQueued(m_pImpl->stream);
        if (queued < maxQueued) {
            return BUFFER_IN_SYNC;
        }

        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return BUFFER_TIMEOUT;
        }

        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        auto waitSlice = std::min<std::chrono::milliseconds>(remaining, std::chrono::milliseconds(4));
        std::unique_lock<std::mutex> lock(m_pImpl->mtx);
        m_pImpl->cv.wait_for(lock, waitSlice);
    }
}

// ============================================================================
// CDSound
// ============================================================================
CDSound::CDSound(HWND hWnd, HANDLE hNotification)
    : m_hWndTarget(hWnd),
      m_hNotificationHandle(hNotification),
      m_iSelectedDevice(0),
      m_bSDLInitialized(false) {
    if (!g_headlessAudioMode) {
        if (!SDL_WasInit(SDL_INIT_AUDIO)) {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
                m_bSDLInitialized = true;
            }
        }
    }
}

CDSound::~CDSound() {
    CloseDevice();
    ClearEnumeration();
}

bool CDSound::SetupDevice(int iDevice) {
    if (m_devices.empty()) {
        EnumerateDevices();
    }
    if (iDevice < 0 || static_cast<size_t>(iDevice) >= m_devices.size()) {
        m_iSelectedDevice = 0;
    } else {
        m_iSelectedDevice = static_cast<unsigned int>(iDevice);
    }
    return true;
}

void CDSound::CloseDevice() {
    // Individual channels own their SDL_AudioStream
}

int CDSound::CalculateBufferLength(int BufferLen, int Samplerate, int Samplesize, int Channels) const {
    return ((Samplerate * BufferLen) / 1000) * (Samplesize / 8) * Channels;
}

CDSoundChannel *CDSound::OpenChannel(int SampleRate, int SampleSize, int Channels, int BufferLength, int Blocks) {
    if (SampleRate <= 0) SampleRate = 44100;
    if (SampleSize != 8 && SampleSize != 16) SampleSize = 16;
    if (Channels <= 0) Channels = 1;
    if (BufferLength <= 0) BufferLength = 40;
    if (Blocks < 2) Blocks = 2;

    int soundBufferSize = CalculateBufferLength(BufferLength, SampleRate, SampleSize, Channels);
    int blockSize = soundBufferSize / Blocks;
    int frameAlign = (SampleSize / 8) * Channels;
    if (frameAlign <= 0) frameAlign = 2;
    blockSize = std::max(frameAlign * 64, (blockSize / frameAlign) * frameAlign);
    soundBufferSize = blockSize * Blocks;

    auto *pChannel = new CDSoundChannel();
    pChannel->m_hNotification = m_hNotificationHandle;
    pChannel->m_iSampleRate = static_cast<unsigned int>(SampleRate);
    pChannel->m_iSampleSize = static_cast<unsigned int>(SampleSize);
    pChannel->m_iChannels = static_cast<unsigned int>(Channels);
    pChannel->m_iBufferLength = static_cast<unsigned int>(BufferLength);
    pChannel->m_iBlocks = static_cast<unsigned int>(Blocks);
    pChannel->m_iBlockSize = static_cast<unsigned int>(blockSize);
    pChannel->m_iSoundBufferSize = static_cast<unsigned int>(soundBufferSize);

    auto *impl = pChannel->m_pImpl;
    impl->sampleRate = pChannel->m_iSampleRate;
    impl->sampleSize = pChannel->m_iSampleSize;
    impl->channels = pChannel->m_iChannels;
    impl->blockSize = pChannel->m_iBlockSize;
    impl->blocks = pChannel->m_iBlocks;
    // Allow queuing up to ~2.5 blocks (around 50-100ms) for smooth glitch-free macOS playback
    impl->maxQueuedBytes = std::max(pChannel->m_iSoundBufferSize, pChannel->m_iBlockSize * 3u);
    impl->interruptEvent = m_hNotificationHandle;
    impl->headless = g_headlessAudioMode;

    if (!g_headlessAudioMode && SDL_WasInit(SDL_INIT_AUDIO)) {
        SDL_AudioSpec spec{};
        spec.freq = SampleRate;
        spec.channels = Channels;
        spec.format = (SampleSize == 8) ? SDL_AUDIO_U8 : SDL_AUDIO_S16;

        SDL_AudioDeviceID targetDev = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        if (m_iSelectedDevice < m_deviceIds.size() && m_deviceIds[m_iSelectedDevice] != 0) {
            targetDev = m_deviceIds[m_iSelectedDevice];
        }

        impl->stream = SDL_OpenAudioDeviceStream(targetDev, &spec, nullptr, nullptr);
        if (!impl->stream && targetDev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
            impl->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        }
        if (impl->stream) {
            SDL_SetAudioStreamGetCallback(impl->stream, &SDLChannelImpl::AudioStreamGetCallback, impl);
            SDL_ResumeAudioStreamDevice(impl->stream);
            impl->playing = true;
        } else {
            // Fall back to headless pacing if no audio hardware is attached
            impl->headless = true;
        }
    } else {
        impl->headless = true;
    }

    return pChannel;
}

void CDSound::CloseChannel(CDSoundChannel *pChannel) {
    delete pChannel;
}

void CDSound::EnumerateDevices() {
    ClearEnumeration();
    m_devices.push_back("Default Audio Output");
    m_deviceIds.push_back(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);

    if (!g_headlessAudioMode && SDL_WasInit(SDL_INIT_AUDIO)) {
        int count = 0;
        SDL_AudioDeviceID *devs = SDL_GetAudioPlaybackDevices(&count);
        if (devs) {
            for (int i = 0; i < count; ++i) {
                const char *name = SDL_GetAudioDeviceName(devs[i]);
                if (name && *name) {
                    m_devices.push_back(name);
                    m_deviceIds.push_back(devs[i]);
                }
            }
            SDL_free(devs);
        }
    }
}

void CDSound::ClearEnumeration() {
    m_devices.clear();
    m_deviceIds.clear();
}

unsigned int CDSound::GetDeviceCount() const {
    return static_cast<unsigned int>(m_devices.size());
}

LPCTSTR CDSound::GetDeviceName(unsigned int iDevice) const {
    if (iDevice < m_devices.size())
        return m_devices[iDevice].c_str();
    return "";
}

int CDSound::MatchDeviceID(LPCTSTR Name) const {
    if (!Name) return 0;
    for (size_t i = 0; i < m_devices.size(); ++i) {
        if (m_devices[i] == Name)
            return static_cast<int>(i);
    }
    return 0;
}
