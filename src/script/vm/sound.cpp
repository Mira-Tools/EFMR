#include "machine.h"
#include <algorithm>

namespace ef::script {
void Machine::sound(const Instruction &i) {
    const auto found=program.soundIds.find(i.a);
    if (found==program.soundIds.end()) throw Fault{"missing sound"};
    const SoundEvent event{found->second,i.b!=0};
    // The last word of a frame counts. The list stays short: nothing takes
    // it while the frame thread is gone, such as in tests and replays.
    std::erase_if(soundEvents,[&](const SoundEvent &e) {return e.sound==event.sound;});
    soundEvents.push_back(event);
}
} // namespace ef::script
