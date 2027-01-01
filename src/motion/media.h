#pragma once
#include "audio_output.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <filesystem>
#include <stdexcept>

// Media Foundation for the decoders of music, sounds and videos.
namespace ef::motion {
using Microsoft::WRL::ComPtr;
constexpr double mediaTicks=1e7; // 100 ns units

// Bound by hand, so a game without any of them never loads the libraries.
struct Media {
    decltype(&::MFStartup) startup{};
    decltype(&::MFCreateMediaType) mediaType{};
    decltype(&::MFCreateAttributes) attributes{};
    decltype(&::MFCreateSourceReaderFromURL) reader{};
    Media();
};
// Stays loaded for the process: shutting down can wait on codecs.
const Media &media();

// One file and its position. Each step throws std::runtime_error with the
// name that is given.
struct MediaReader {
    ComPtr<IMFSourceReader> reader;
    double length{}; // seconds, 0 when unknown
    void open(const std::filesystem::path &path,DWORD stream,IMFAttributes *options,const char *step);
    void seek(double seconds,const char *step);
};
}
