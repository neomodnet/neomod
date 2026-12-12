// Copyright (c) 2014, PG, All rights reserved.
#include "Console.h"

#include "AsyncIOHandler.h"
#include "SString.h"
#include "ConVar.h"
#include "ConVarHandler.h"
#include "Engine.h"
#include "File.h"
#include "Logging.h"
#include "Paths.h"
#include "SyncMutex.h"

#include "fmt/format.h"
#include "Algorithms.h"

#include <cassert>
#include <deque>
#include <span>
#include <utility>
#include <vector>

namespace Console {
namespace {
// log lines waiting to be moved into the scrollback: the only log state shared between threads, appended by the
// logger thread (Console::log) and swapped out by the main thread (Console::updateLog)
Sync::mutex s_pendingLogMutex;
std::deque<LogEntry> s_pendingLog;

// the scrollback (main thread only)
std::deque<LogEntry> s_logEntries;
std::deque<LogEntry> s_incomingLog;  // swap target for s_pendingLog, kept around so its blocks get reused
u64 s_logFirst{0};                   // sequence of s_logEntries.front()
u64 s_logNext{0};                    // sequence the next entry gets

// command history (main thread only)
std::vector<std::string> s_history;
int s_historySelection{-1};

// engine.cfg: whether it existed when it was loaded, and the startup convars as it has them
bool s_haveEngineConfig{false};
std::string s_engineConfigValues;

std::string engineConfigPath() { return Mc::Paths::cfg() + "/engine.cfg"; }

// how commands and configs write an empty value: nothing after a convar's name only asks about it
constexpr std::string_view EMPTY_VALUE = R"("")";

// what the text after a convar's name sets it to (a command gets its text as it is)
std::string_view valueOf(const ConVar &var, std::string_view text) {
    return var.canHaveValue() && text == EMPTY_VALUE ? std::string_view{} : text;
}
}  // namespace

bool processCommand(std::string_view command, Source source) {
    if(command.length() < 1) return false;
    const bool fromFile = source != Source::USER;

    // remove whitespace from beginning/end of string
    SString::trim_inplace(command);

    // handle multiple commands separated by semicolons
    // TODO: some "commands" (like for user skins) can contain semicolons
    // as a workaround, avoid reading semicolon-separated commands from files as separate commands
    if(!fromFile && command.find(';') != std::string::npos && command.find("echo") == std::string::npos) {
        int unprocessed = 0;

        const auto commands = SString::split(command, ';');
        for(const auto command : commands) {
            unprocessed += processCommand(command);
        }
        // TODO:
        // if(unprocessed == 0) {
        (void)unprocessed;
        return true;
        // }
    }

    // separate convar name and value
    const auto tokens = SString::split(command, ' ');
    std::string commandName;
    std::string commandValue;
    for(size_t i = 0; i < tokens.size(); i++) {
        if(i == 0)
            commandName = tokens[i];
        else {
            commandValue.append(tokens[i]);
            if(i < (tokens.size() - 1)) commandValue.push_back(' ');
        }
    }

    // get convar
    ConVar *var = cvars().getConVarByName(commandName);
    if(source == Source::STARTUP && (!var || !var->isFlagSet(cv::STARTUP))) {
        debugLog("engine.cfg: {:s} isn't a startup setting", commandName);
        return false;
    }
    if(!var) {
        // (it may belong to code that isn't there yet)
        if(source == Source::CONFIG && !commandValue.empty()) {
            cvars().keepConfigValue(commandName, commandValue);
            return true;
        }
        debugLog("Unknown command: {:s}", commandName);
        return false;
    }

    if(fromFile && var->isFlagSet(cv::NOLOAD)) {
        return false;
    }

    // other configs only hand startup convars over while there is no engine.cfg
    if(fromFile && source != Source::STARTUP && var->isFlagSet(cv::STARTUP) && s_haveEngineConfig) {
        debugLog("{:s} is a startup setting, it's read from engine.cfg", commandName);
        return false;
    }

    // (a command's name by itself runs it without arguments, a convar's just asks about it: see below)
    const bool query = commandValue.empty() && var->canHaveValue();
    commandValue = std::string{fromFile ? configValue(*var, commandValue) : valueOf(*var, commandValue)};

    // set new value (this handles all callbacks internally)
    auto result = CvarSetResult::APPLIED;
    if(!query) {
        result = var->setValue(commandValue);
        if(result == CvarSetResult::INVALID) {
            debugLog("{:s}: \"{:s}\" is not a valid {:s} value", commandName, commandValue,
                     ConVar::typeToString(var->getType()));
            return false;
        }
        if(result == CvarSetResult::DENIED || result == CvarSetResult::VETOED) {
            debugLog("{:s} can't be {:s} {:s}", commandName, var->canHaveValue() ? "changed" : "run",
                     result == CvarSetResult::DENIED ? "by the client" : "right now");
            return false;
        }
    }

    // log
    if(cv::console_logging.getBool() && !var->isFlagSet(cv::HIDDEN)) {
        std::string logMessage;

        bool doLog = false;
        if(query) {
            doLog = true;

            logMessage = commandName;
            logMessage.append(fmt::format(" = \"{:s}\" ( def. \"{:s}\" , ", var->getString(), var->getDefaultString()));
            logMessage.append(ConVar::typeToString(var->getType()));
            logMessage.append(", ");
            logMessage.append(ConVar::flagsToString(var->getFlags()));
            logMessage.append(" )");

            std::string_view helpstring = var->getHelpstring();
            if(helpstring.length() > 0) {
                logMessage.append(" - ");
                logMessage.append(helpstring);
            }
        } else if(var->canHaveValue()) {
            doLog = true;

            logMessage = commandName;
            logMessage.append(" : ");
            logMessage.append(var->getString());
            if(result == CvarSetResult::MASKED) {
                const std::string why =
                    var->isLocked() ? "locked"s
                                    : fmt::format("forced by the {:s}", ConVar::editorToString(var->getMaster()));
                logMessage.append(fmt::format(" ({:s}, \"{:s}\" is kept for later)", why, commandValue));
            }
        }

        if(logMessage.length() > 0 && doLog) debugLog("{:s}", logMessage);
    }

    return true;
}

// TODO: move this bullshit osu_ prefix rewriting out of engine code or preferably dont do it at all
void execConfigFile(std::string_view filename_view, Source source) {
    if(filename_view.empty()) return;
    std::string filename{filename_view};
    File::normalizeSlashes(filename);

    const bool is_absolute = filename.contains('/');
    if(!is_absolute) {  // allow absolute paths
        filename = fmt::format("{}/{}", Mc::Paths::cfg(), filename_view);
    } else if(source == Source::CONFIG) {
        source = Source::OTHER_INSTALL_CONFIG;
    }

    // handle extension
    if(!filename.ends_with(".cfg")) filename.append(".cfg");

    bool needs_write = false;

    std::string rewritten_file;

    {
        File configFile(filename, File::MODE::READ);
        if(!configFile.canRead()) {
            debugLog("NOTICE: file \"{:s}\" not found!", filename);
            return;
        }

        // collect commands first
        std::vector<std::string> cmds;
        for(auto line = configFile.readLine(); !line.empty() || configFile.canRead(); line = configFile.readLine()) {
            // only process non-empty lines
            if(!line.empty() && !SString::is_comment(line) && !SString::is_comment(line, "#")) {
                // McOsu used to prefix all convars with "osu_". Maybe it made sense when McEngine was
                // a separate thing, but in neomod everything is related to osu anyway, so it's redundant.
                // So, to avoid breaking old configs, we're removing the prefix for (almost) all convars here.
                if(line.starts_with("osu_") && !line.starts_with("osu_folder")) {
                    line.erase(0, 4);
                    // DON'T OVERWRITE CONFIGS COMING FROM OTHER INSTALLATIONS!!!
                    needs_write = source == Source::CONFIG;
                }

                // add command
                cmds.push_back(line);
            }

            rewritten_file.append(line);
            rewritten_file.push_back('\n');
        }

        // process the collected commands
        for(const auto &cmd : cmds) processCommand(cmd, source);
    }

    // if we don't remove prefixed lines, this could prevent users from
    // setting some convars back to their default value
    if(needs_write) {
        if(is_absolute) {
            fubar_abort();
        }
        Mc::Registration write = io->write(filename, rewritten_file, [filename](bool success) {
            if(!success) {
                debugLog("WARNING: failed to write out config to {}!", filename);
            }
        });
        write.detach();
    }

    // startup convars it handed over go into engine.cfg right away, before this config can lose them
    if(source != Source::STARTUP && !s_haveEngineConfig) saveEngineConfig();
}

std::string_view configValue(const ConVar &var, std::string_view text) {
    if(var.getType() != ConVar::CONVAR_TYPE::STRING) {
        if(const size_t comment = text.starts_with("//") ? 0 : text.find(" //"); comment != std::string_view::npos) {
            text = text.substr(0, comment);
            SString::trim_inplace(text);
        }
    }
    return valueOf(var, text);
}

std::string makeConfig(std::string_view previous, Source source) {
    const bool startup = source == Source::STARTUP;
    std::string config;
    for(auto line : SString::split(previous, '\n')) {
        SString::trim_inplace(line);
        if(line.empty()) continue;
        if(!SString::is_comment(line, "#") && !SString::is_comment(line, "//")) {
            // written below from the convar or the kept value, or into the other kind of config
            const std::string_view name = line.substr(0, line.find(' '));
            const ConVar *var = cvars().getConVarByName(name);
            const auto kept = cvars().getKeptValues().find(name);
            if((var && !var->isFlagSet(cv::NOSAVE)) ||
               (!startup && kept != cvars().getKeptValues().end() && kept->second.save)) {
                continue;
            }
        }
        config.append(line);
        config.push_back('\n');
    }

    if(!config.empty()) config.append("\n\n");

    const auto addValue = [&](std::string_view name, std::string_view value) {
        config.append(fmt::format("{} {}\n", name, value.empty() ? EMPTY_VALUE : value));
    };

    // (the client's own values: what a skin/the server/a multiplayer room is forcing right now isn't ours to keep)
    for(const auto *var : cvars().getConVarArray()) {
        if(!var->canHaveValue() || var->isFlagSet(cv::NOSAVE) || var->isFlagSet(cv::STARTUP) != startup ||
           var->isClientDefault()) {
            continue;
        }
        addValue(var->getName(), var->getClientString());
    }
    if(!startup) {
        for(const auto &[name, kept] : cvars().getKeptValues()) {
            if(kept.save && kept.text) addValue(name, *kept.text);
        }
    }
    return config;
}

void loadEngineConfig() {
    s_haveEngineConfig = File::exists(engineConfigPath()) == File::FILETYPE::FILE;
    if(s_haveEngineConfig) execConfigFile("engine", Source::STARTUP);
    s_engineConfigValues = makeConfig({}, Source::STARTUP);
}

void saveEngineConfig() {
    std::string values = makeConfig({}, Source::STARTUP);
    if(values == s_engineConfigValues) return;

    const std::string path = engineConfigPath();
    std::string previous;
    if(File file(path); file.canRead()) previous = file.readToString();

    File::createDirectoryRecursive(Mc::Paths::cfg());
    if(File file(path, File::MODE::WRITE);
       !file.canWrite() || !file.writeLine(makeConfig(previous, Source::STARTUP), false) || !file.commit()) {
        debugLog("WARNING: couldn't write {:s}", path);
        return;
    }
    s_engineConfigValues = std::move(values);
}

void log(std::string_view text, Color color) {
    assert(!text.ends_with('\n') && !text.ends_with('\r') && "Console log strings can't end with a newline.");

    // split on any newlines inside the string (before taking the lock, so the main thread's poll finds it free)
    std::vector<std::string_view> split;
    std::span<const std::string_view> lines{&text, 1};
    if(text.find('\n') != std::string_view::npos) {
        SString::split_newlines(split, text);
        for(auto &line : split) SString::trim_inplace(line);
        std::erase_if(split, [](std::string_view line) { return line.empty(); });
        lines = split;
    }

    const auto maxLines = static_cast<size_t>(Mc::max(1, cv::console_scrollback_lines.getInt()));

    Sync::scoped_lock lock(s_pendingLogMutex);
    for(const auto line : lines) s_pendingLog.emplace_back(std::string{line}, color);
    // bounded like the scrollback, for when the main thread is away for a while
    while(s_pendingLog.size() > maxLines) s_pendingLog.pop_front();
}

void updateLog() {
    // the logger thread may be mid-append; rather than wait for it, the batch is picked up next frame
    if(!s_pendingLogMutex.try_lock()) return;
    s_incomingLog.swap(s_pendingLog);
    s_pendingLogMutex.unlock();
    if(s_incomingLog.empty()) return;

    for(auto &entry : s_incomingLog) s_logEntries.push_back(std::move(entry));
    s_logNext += s_incomingLog.size();
    s_incomingLog.clear();

    const auto maxLines = static_cast<size_t>(Mc::max(1, cv::console_scrollback_lines.getInt()));
    while(s_logEntries.size() > maxLines) {
        s_logEntries.pop_front();
        ++s_logFirst;
    }
}

void clearLog() {
    // takes what was logged until now along (as far as it can be picked up without waiting)
    updateLog();
    s_logEntries.clear();
    s_logFirst = s_logNext;
}

LogRange getLogRange() { return {.first = s_logFirst, .next = s_logNext}; }

const LogEntry &getLogEntry(u64 seq) {
    assert(seq >= s_logFirst && seq < s_logNext);
    return s_logEntries[seq - s_logFirst];
}

void submit(std::string_view command) {
    s_historySelection = -1;
    if(command.empty()) return;

    s_history.emplace_back(command);
    processCommand(command);
    Logger::flush();  // make sure it's output immediately
}

std::string_view cycleHistory(int dir) {
    if(s_history.empty()) return {};

    const int size = static_cast<int>(s_history.size());
    if(dir > 0)
        s_historySelection = (s_historySelection > size - 2) ? 0 : s_historySelection + 1;
    else
        s_historySelection = (s_historySelection < 1) ? size - 1 : s_historySelection - 1;

    return s_history[s_historySelection];
}

std::vector<Suggestion> getSuggestions(std::string_view input) {
    std::vector<Suggestion> suggestions;
    for(const auto *var : cvars().getConVarByLetter(input)) {
        std::string display{var->getName()};
        if(var->canHaveValue()) {
            switch(var->getType()) {
                using enum ConVar::CONVAR_TYPE;
                case BOOL:
                    display.append(fmt::format(" {}", (int)var->getBool()));
                    break;
                case INT:
                    display.append(fmt::format(" {}", var->getInt()));
                    break;
                case FLOAT:
                    display.append(fmt::format(" {:g}", var->getFloat()));
                    break;
                case STRING:
                    display.append(" ");
                    display.append(var->getString());
                    break;
            }
        }
        suggestions.push_back({.command = var->getName(), .display = std::move(display), .help = var->getHelpstring()});
    }
    return suggestions;
}
}  // namespace Console
