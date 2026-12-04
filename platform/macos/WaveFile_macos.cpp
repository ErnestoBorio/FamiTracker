#include "stdafx.h"
#include "WaveFile.h"

#include <cstdio>
#include <cstdint>
#include <cstring>

namespace {
void WriteLE16(FILE *f, uint16_t v) {
    uint8_t b[2] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF)
    };
    std::fwrite(b, 1, 2, f);
}

void WriteLE32(FILE *f, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF)
    };
    std::fwrite(b, 1, 4, f);
}
} // namespace

CWaveFile::CWaveFile() : m_pFile(nullptr), m_iDataSize(0) {}

CWaveFile::~CWaveFile() {
    CloseFile();
}

bool CWaveFile::OpenFile(LPTSTR Filename, int SampleRate, int SampleSize, int Channels) {
    CloseFile();
    if (!Filename || !*Filename)
        return false;

    m_pFile = std::fopen(Filename, "wb");
    if (!m_pFile)
        return false;

    m_iDataSize = 0;

    const uint16_t audioFormat = 1; // PCM
    const uint16_t numChannels = static_cast<uint16_t>(Channels);
    const uint32_t sampleRate = static_cast<uint32_t>(SampleRate);
    const uint16_t bitsPerSample = static_cast<uint16_t>(SampleSize);
    const uint16_t blockAlign = static_cast<uint16_t>((bitsPerSample / 8) * numChannels);
    const uint32_t byteRate = sampleRate * blockAlign;

    // RIFF header (sizes patched on CloseFile)
    std::fwrite("RIFF", 1, 4, m_pFile);
    WriteLE32(m_pFile, 36);
    std::fwrite("WAVE", 1, 4, m_pFile);

    // fmt chunk
    std::fwrite("fmt ", 1, 4, m_pFile);
    WriteLE32(m_pFile, 16);
    WriteLE16(m_pFile, audioFormat);
    WriteLE16(m_pFile, numChannels);
    WriteLE32(m_pFile, sampleRate);
    WriteLE32(m_pFile, byteRate);
    WriteLE16(m_pFile, blockAlign);
    WriteLE16(m_pFile, bitsPerSample);

    // data chunk header (size patched on CloseFile)
    std::fwrite("data", 1, 4, m_pFile);
    WriteLE32(m_pFile, 0);

    return true;
}

void CWaveFile::CloseFile() {
    if (!m_pFile)
        return;

    const uint32_t dataSize = m_iDataSize;
    const uint32_t riffSize = 36 + dataSize;

    std::fseek(m_pFile, 4, SEEK_SET);
    WriteLE32(m_pFile, riffSize);
    std::fseek(m_pFile, 40, SEEK_SET);
    WriteLE32(m_pFile, dataSize);

    std::fclose(m_pFile);
    m_pFile = nullptr;
    m_iDataSize = 0;
}

void CWaveFile::WriteWave(char *Data, int Size) {
    if (!m_pFile || !Data || Size <= 0)
        return;
    size_t written = std::fwrite(Data, 1, static_cast<size_t>(Size), m_pFile);
    m_iDataSize += static_cast<uint32_t>(written);
}
