#pragma once
// Copyright (c) 2014, PG & 2025, WH, All rights reserved.

#include "Color.h"
#include "types.h"

#include <string>
#include <string_view>
#include <vector>

class ConVar;

// command processing plus the state every console view shares (log scrollback, command history, suggestions)
// the logger thread hands over log lines at any time (log()), the main thread moves them into the scrollback once per
// frame (updateLog()) and the views read it from there, without any locking
namespace Console {
// where a command comes from: configs don't set NOLOAD convars and may have a comment after a number, and a value for a
// name no convar has is kept from our own configs (in the cfg folder) for the convar that registers under it later.
// startup convars (cv::STARTUP) only come from engine.cfg, once it exists
enum class Source : u8 {
    USER,
    CONFIG,
    OTHER_INSTALL_CONFIG,  // (given by an absolute path: another installation's, imported from)
    STARTUP,               // engine.cfg
};
bool processCommand(std::string_view command, Source source = Source::USER);
void execConfigFile(std::string_view filename_view, Source source = Source::CONFIG);

// what a config's text sets a convar to: "" is the empty value, a number may have a comment after it, and other text
// may be anything (urls...)
[[nodiscard]] std::string_view configValue(const ConVar &var, std::string_view text);

// allow_mp_invites = "true" ( def. "true"), bool, client - allow multiplayer game invites from all users
[[nodiscard]] std::string describe(const ConVar &var);

// a config of the client's values for `source` to read: the startup convars for engine.cfg, every other convar
// (including those kept for names without one) for the rest. whatever else `previous` has (comments, lines nothing
// here knows about) stays as it was
[[nodiscard]] std::string makeConfig(std::string_view previous, Source source = Source::CONFIG);

// engine.cfg holds the startup convars, loaded before the engine starts.
// saving writes it if a startup convar changed since it was loaded
void loadEngineConfig();
void saveEngineConfig();

// log scrollback
struct LogEntry {
    std::string text;
    Color color;
};

// sequences of the oldest retained entry and of the one after the newest
struct LogRange {
    u64 first;
    u64 next;
};

// any thread. newlines must be stripped before being sent here (see Logging.cpp), embedded newlines split into
// multiple entries
void log(std::string_view text, Color color = Colors::WHITE);

// everything below is main thread only

// moves the lines logged since the last call into the scrollback (the engine calls it before the views tick).
// never waits for the logger thread: a batch it is still appending to is picked up next frame
void updateLog();
void clearLog();
// one sequence per appended entry, so views only re-read when it moved; clearLog() moves first up to next
[[nodiscard]] LogRange getLogRange();
// seq must be inside getLogRange(); the reference is valid until the next updateLog()/clearLog()
[[nodiscard]] const LogEntry &getLogEntry(u64 seq);

// command history
// history push + processCommand + log flush (an empty command only resets the history selection)
void submit(std::string_view command);
// dir > 0 = newer, dir < 0 = older, wrapping around; empty if there is no history
[[nodiscard]] std::string_view cycleHistory(int dir);

// suggestions
struct Suggestion {
    std::string_view command;  // convar name
    std::string display;       // name plus current value
    std::string_view help;
};
[[nodiscard]] std::vector<Suggestion> getSuggestions(std::string_view input);
};  // namespace Console
