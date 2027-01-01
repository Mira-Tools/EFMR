#pragma once
#include "control/binds.h"
#include "control/pipe.h"
#include <span>

namespace ef::vk {
// Frame-thread side of the control pipe (docs/control.md). Apart from
// start_control, render thread only, under rt->guard.
struct ControlState {
    control::Server server;
    // Requests waiting for a reload to settle or for their frame.
    std::vector<std::shared_ptr<control::Exchange>> reloads,actions;
    // Mod folders and script keys switched off for this session: as asked,
    // and as the loaded scripts have them.
    PackChoices packs,loadedPacks;
    std::vector<ControlAction> applied;
    control::Status published;
    // Changes whenever another script set takes over. Indices of keys and
    // menus are valid only within one generation.
    uint32_t generation{},failures{};
};
void start_control(const char *version);
// Takes new requests. Returns true if one asks for a reload.
bool take_control();
// The user's own shortcuts, from the file and against every key in use.
void configure_binds();
// Actions for this frame's scripts, from the pipe and then from the user's
// shortcuts. Empty unless some are waiting.
std::span<ControlAction> control_actions(bool hidden);
// Replies to the actions that ran. Others wait for a later frame.
void finish_control();
void control_loaded();
// Logs the settled line and answers every waiting reload request.
void control_settled(control::Reload reload);
void publish_control();
void close_control();
}
