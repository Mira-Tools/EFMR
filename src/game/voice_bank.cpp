#include "voice_bank.h"
#include <cstring>

namespace ef::voices {
namespace {
constexpr uint32_t tag(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0]))|uint32_t(uint8_t(s[1]))<<8|uint32_t(uint8_t(s[2]))<<16|uint32_t(uint8_t(s[3]))<<24;
}
uint32_t word(const uint8_t *p) {uint32_t v;std::memcpy(&v,p,4);return v;}
// Of a sound: its number, plug-in, kind of stream, recording, bytes in memory
// and flags.
constexpr size_t soundHead=18,streamAt=8,sourceAt=9,sizeAt=13;
// The version of 2023.1 and its neighbours, which have the same head.
constexpr uint32_t oldest=145,newest=150;
}
void BankReader::go(State next) {
    if (next==Object && !objects--) next=Done;
    state=next;
    have=0;
}
void BankReader::skip(uint64_t n,State next) {
    left=n;
    after=next;
    go(n?Skip:next);
}
void BankReader::feed(uint64_t position,uint8_t *data,size_t size) {
    if (state==Broken || state==Done) return;
    if (position<expected || (position>expected && (state!=Skip || position-expected>left))) {
        state=Broken;
        return;
    }
    if (position>expected) {
        left-=position-expected;
        if (!left) go(after);
    }
    expected=position+size;
    const auto collect=[&](size_t n,auto &&each) {
        while (size && have<n) {
            head[have]=*data;
            each(have,*data);
            ++have;++data;--size;
        }
        return have==n;
    };
    const auto keep=[](size_t,uint8_t &) {};
    while (size) switch (state) {
    case Chunk: {
        if (!collect(8,keep)) return;
        const auto name=word(head);
        length=word(head+4);
        if (first) {
            first=false;
            if (name!=tag("BKHD") || length<4) {state=Broken;return;}
            go(Count);
            objects=~0u; // the version is next
        } else if (name==tag("HIRC")) {
            if (length<4) {state=Broken;return;}
            go(Count);
        } else skip(length,Chunk);
        break;
    }
    case Count: {
        if (!collect(4,keep)) return;
        const auto value=word(head);
        if (objects==~0u) {
            objects=0;
            if (value<oldest || value>newest) {state=Broken;return;}
            skip(length-4,Chunk);
        } else {
            objects=value;
            go(Object);
        }
        break;
    }
    case Object: {
        if (!collect(5,keep)) return;
        length=word(head+1);
        if (head[0]!=2) {skip(length,Object);break;}
        if (length<soundHead) {state=Broken;return;}
        go(Sound);
        apply=false;
        break;
    }
    case Sound: {
        const bool whole=collect(soundHead,[&](size_t i,uint8_t &byte) {
            if (i==streamAt) {
                sound={word(head),word(head+4),0,byte};
                apply=change.source && sound.encoding()==change.encoding && byte<=2;
                // A start in memory would have to match the new recording.
                if (apply && byte==1) byte=2;
            } else if (!apply || i<sourceAt) return;
            else if (i<sizeAt) byte=uint8_t(change.source>>8*(i-sourceAt));
            else if (i<sizeAt+4) byte=uint8_t((sound.stream?0:change.size)>>8*(i-sizeAt));
        });
        if (!whole) return;
        sound.source=word(head+sourceAt);
        ++sounds;
        if (apply) ++changed;
        if (found) found(sound);
        skip(length-soundHead,Object);
        break;
    }
    case Skip: {
        const auto n=left<size?size_t(left):size;
        data+=n;size-=n;left-=n;
        if (!left) go(after);
        break;
    }
    default:return;
    }
}
}
