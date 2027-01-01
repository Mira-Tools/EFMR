#include "media.h"
#include <algorithm>

namespace ef::motion {
Media::Media() {
    const auto platform=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto readers=LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!platform || !readers) throw std::runtime_error("Media Foundation is not installed");
    startup=reinterpret_cast<decltype(startup)>(GetProcAddress(platform,"MFStartup"));
    mediaType=reinterpret_cast<decltype(mediaType)>(GetProcAddress(platform,"MFCreateMediaType"));
    attributes=reinterpret_cast<decltype(attributes)>(GetProcAddress(platform,"MFCreateAttributes"));
    reader=reinterpret_cast<decltype(reader)>(GetProcAddress(readers,"MFCreateSourceReaderFromURL"));
    if (!startup || !mediaType || !attributes || !reader) throw std::runtime_error("Media Foundation is incomplete");
    check(startup(MF_VERSION,MFSTARTUP_LITE),"media start");
}
const Media &media() {
    static const Media m;
    return m;
}

void MediaReader::open(const std::filesystem::path &path,DWORD stream,IMFAttributes *options,const char *step) {
    check(media().reader(std::filesystem::absolute(path).c_str(),options,&reader),step);
    check(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS),FALSE),step);
    check(reader->SetStreamSelection(stream,TRUE),step);
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE),MF_PD_DURATION,&value)) &&
        value.vt==VT_UI8) length=double(value.uhVal.QuadPart)/mediaTicks;
    PropVariantClear(&value);
}
void MediaReader::seek(double seconds,const char *step) {
    PROPVARIANT value;
    PropVariantInit(&value);
    value.vt=VT_I8;
    value.hVal.QuadPart=LONGLONG(std::max(seconds,0.)*mediaTicks);
    check(reader->SetCurrentPosition(GUID_NULL,value),step);
}
}
