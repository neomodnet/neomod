// Copyright (c) 2025, kiwec, All rights reserved.
#include "Storyboard.h"

#include "Osu.h"  // osuBaseResolution (static)
#include "AnimationHandler.h"
#include "AsyncPool.h"
#include "ContainerRanges.h"
#include "BeatmapFile/BeatmapFile.h"
#include "DatabaseBeatmap.h"
#include "Engine.h"
#include "Environment.h"
#include "File.h"
#include "Graphics.h"
#include "Hashing.h"
#include "HitSounds.h"
#include "Image.h"
#include "Logging.h"
#include "OsuConVars.h"
#include "Parsing.h"
#include "ResourceManager.h"
#include "SString.h"
#include "Skin.h"
#include "Sound.h"
#include "SoundEngine.h"
#include "VertexArrayObject.h"
#include "crypto.h"
#include "Algorithms.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>
#include <variant>

// NOLINTBEGIN(cppcoreguidelines-init-variables)

using neomod::BeatmapFile;
using neomod::HitSoundUtils::ResolvedHitSound;
using Ease = AnimationHandler::Ease;
using Layer = Storyboard::Layer;

namespace {

constexpr f64 INF = std::numeric_limits<f64>::infinity();
constexpr u32 NO_FILE = std::numeric_limits<u32>::max();
constexpr u32 NO_INDEX = std::numeric_limits<u32>::max();
constexpr f64 SLOT_STEP = 1000.0 / 60.0;

// a property going from one value to another over [start, end]
template <typename T>
struct Command {
    f64 start;
    f64 end;
    T from;
    T to;
    Ease easing;
    f64 reach{-INF};  // the latest end of this command and the ones before it in its list
};

template <typename T>
struct List {
    u32 first{0};
    u32 count{0};

    [[nodiscard]] bool empty() const { return this->count == 0; }
};

template <typename T>
using Commands = List<Command<T>>;

template <template <typename> typename Of>
struct PerProperty {
    Of<f32> x, y, scale, rotation, alpha;  // (x, y: MX and MY)
    Of<vec2> move, vectorScale;
    Of<vec3> colour;
    Of<bool> flipH, flipV, additive;

    // fn(mine, theirs) for each property
    template <typename Other, typename Fn>
    void each(Other &other, Fn &&fn) {
        fn(this->x, other.x), fn(this->y, other.y), fn(this->scale, other.scale), fn(this->rotation, other.rotation);
        fn(this->alpha, other.alpha), fn(this->move, other.move), fn(this->vectorScale, other.vectorScale);
        fn(this->colour, other.colour), fn(this->flipH, other.flipH), fn(this->flipV, other.flipV);
        fn(this->additive, other.additive);
    }
};

// the commands of a sprite, a loop or a trigger, per property, sorted by start (then end) time
struct Group : PerProperty<Commands> {
    f64 start{INF};
    f64 end{-INF};

    [[nodiscard]] bool empty() const { return this->start > this->end; }
};

// commands repeated `iterations` times after `start`
struct Loop {
    f64 start;
    i32 iterations;
    Group cmds{};

    [[nodiscard]] f64 duration() const { return this->cmds.end - this->cmds.start; }
};

struct TriggerCondition {
    enum class Kind : u8 { PASSING, FAILING, HIT_OBJECT_HIT, HIT_SOUND };
    Kind kind;

    // filters for HIT_SOUND
    std::optional<u8> normalSet{};
    std::optional<u8> additionSet{};
    u8 additions{0};  // any of these (0: no filter)
    std::optional<i32> index{};

    [[nodiscard]] bool matches(const Storyboard::HitSound &sound) const {
        if(this->normalSet && sound.normalSet != *this->normalSet) return false;
        if(this->additions != 0 && (sound.additions & this->additions) == 0) return false;
        if(this->additionSet && (sound.additions == 0 || sound.additionSet != *this->additionSet)) return false;
        if(this->index && (i32)sound.index != *this->index) return false;
        return true;
    }
};

// commands executed when `condition` matches between `start` and `end`
struct Trigger {
    TriggerCondition condition;
    f64 start;
    f64 end;
    i32 groupNumber;  // (0: none) firing one stops others in the same group
    Group cmds{};
};

struct Sprite {
    Layer layer;
    vec2 origin;
    vec2 pos;
    u32 path{0};
    u32 frameCount{0};
    f64 frameDelay{0.0};
    bool loopForever{true};
    Group cmds{};
    List<Loop> loops{};
    List<Trigger> triggers{};

    f64 start{0.0};
    f64 end{0.0};
    f64 earliestCommand{0.0};
    u32 firstImage{0};

    u32 slots{NO_INDEX};  // for a sprite with S and V, or M and MX/MY
    u32 fired{NO_INDEX};  // for a sprite with triggers

    // a parameter with a zero-length P of its kind anywhere (own commands, loops, triggers) is on until one applies
    bool instantFlipH{false};
    bool instantFlipV{false};
    bool instantAdditive{false};

    [[nodiscard]] bool isLive(f64 time) const { return time >= this->start && time <= this->end; }
};

struct Lists {
    std::tuple<std::vector<Command<f32>>, std::vector<Command<vec2>>, std::vector<Command<vec3>>,
               std::vector<Command<bool>>, std::vector<Loop>, std::vector<Trigger>>
        all;

    template <typename T>
    [[nodiscard]] std::vector<T> &of() {
        return std::get<std::vector<T>>(this->all);
    }

    template <typename T>
    [[nodiscard]] Mc::span<const T> operator[](List<T> list) const {
        return Mc::span{std::get<std::vector<T>>(this->all)}.subspan(list.first, list.count);
    }
};

template <typename T>
using CommandVector = std::vector<Command<T>>;

struct GroupBuilder : PerProperty<CommandVector> {
    f64 start{INF};
    f64 end{-INF};

    template <typename T>
    void add(std::vector<Command<T>> &list, Command<T> cmd) {
        if(cmd.end < cmd.start) cmd.end = cmd.start;
        list.push_back(cmd);
        this->start = Mc::min(this->start, cmd.start);
        this->end = Mc::max(this->end, cmd.end);
    }

    [[nodiscard]] Group build(Lists &lists) {
        Group group;
        group.start = std::exchange(this->start, INF);
        group.end = std::exchange(this->end, -INF);
        group.each(*this, [&lists]<typename T>(Commands<T> &range, std::vector<Command<T>> &cmds) {
            Mc::ranges::stable_sort(cmds, [](const Command<T> &a, const Command<T> &b) {
                return a.start != b.start ? a.start < b.start : a.end < b.end;
            });
            f64 reach = -INF;
            for(auto &cmd : cmds) cmd.reach = reach = Mc::max(reach, cmd.end);
            auto &all = lists.of<Command<T>>();
            range = {.first = (u32)all.size(), .count = (u32)cmds.size()};
            all.insert(all.end(), cmds.begin(), cmds.end());
            cmds.clear();
        });
        return group;
    }
};

struct Sample {
    f64 time;
    Layer layer;
    std::string path;
    f32 volume;  // 0 to 1
    u32 sound{0};
};

struct FiredTrigger {
    u32 trigger;
    f64 time;
};

// the command a property takes its value from at a time, out of every group of a sprite (each placed `offset` later):
// the running one that comes first (by start, then end), else the finished one that comes last (its end value), else
// the first one still to come (its start value); on equal times, the group seen first comes first
template <typename T>
struct Pick {
    struct At {
        const Command<T> *cmd{nullptr};
        f64 offset{0.0};

        [[nodiscard]] bool before(const Command<T> &other, f64 otherOffset) const {
            const f64 start = this->cmd->start + this->offset, otherStart = other.start + otherOffset;
            return start != otherStart ? start < otherStart : this->cmd->end + this->offset < other.end + otherOffset;
        }
    };
    At running, past, future;

    void one(const Command<T> &cmd, f64 offset, f64 time) {
        if(time > cmd.end + offset) {
            if(!this->past.cmd || !At{&cmd, offset}.before(*this->past.cmd, this->past.offset)) {
                this->past = {&cmd, offset};
            }
        } else if(time >= cmd.start + offset) {
            if(!this->running.cmd || At{&cmd, offset}.before(*this->running.cmd, this->running.offset)) {
                this->running = {&cmd, offset};
            }
        } else if(!this->future.cmd || At{&cmd, offset}.before(*this->future.cmd, this->future.offset)) {
            this->future = {&cmd, offset};
        }
    }

    // a list sorted by start time: the first running one is the first whose reach gets to `time`, and with none
    // running the last one started is the last finished
    void sorted(Mc::span<const Command<T>> cmds, f64 offset, f64 time) {
        const f64 local = time - offset;
        const auto started = Mc::ranges::upper_bound(cmds, local, {}, &Command<T>::start);
        if(const auto first =
               Mc::lower_bound(cmds.begin(), started, local, [](const Command<T> &c, f64 t) { return c.reach < t; });
           first != started) {
            this->one(*first, offset, time);
        } else if(started != cmds.begin()) {
            this->one(*std::prev(started), offset, time);
        }
        if(started != cmds.end()) this->one(*started, offset, time);
    }

    // a loop's list: the commands that start by `split` (in the iteration's time) are `current` later, the rest
    // `previous`
    void loop(Mc::span<const Command<T>> cmds, f64 current, f64 previous, f64 split, f64 time) {
        const auto rest = Mc::ranges::upper_bound(cmds, split, {}, &Command<T>::start);
        this->sorted({cmds.begin(), rest}, current, time);
        for(auto it = rest; it != cmds.end(); ++it) this->one(*it, previous, time);
    }

    // a running command's value
    [[nodiscard]] static T eased(const At &at, f64 time) {
        const Command<T> &cmd = *at.cmd;
        if(cmd.end <= cmd.start) return cmd.to;
        const f32 progress = AnimationHandler::ease(cmd.easing, (time - at.offset - cmd.start) / (cmd.end - cmd.start));
        return cmd.from + (cmd.to - cmd.from) * progress;
    }

    [[nodiscard]] std::optional<T> value(f64 time) const {
        if(this->running.cmd) return eased(this->running, time);
        if(this->past.cmd) return this->past.cmd->to;
        if(this->future.cmd) return this->future.cmd->from;
        return std::nullopt;
    }

    // a parameter is on while a P of its kind runs; after one, only if it had no length; before any, `initial`
    [[nodiscard]] bool parameter(bool initial) const {
        if(this->running.cmd) return true;
        if(this->past.cmd) return this->past.cmd->to;
        return initial;
    }
};

// every property's pick
using Picks = PerProperty<Pick>;

// scale and position of a sprite with S and V, or M and MX/MY: each pair goes by shared flags (a frame applies one
// command of the pair, and a value it doesn't set stays as it was), so what shows depends on the frames before. Use
// Impl::playTo() to get them for a time: frames are played on a 60 Hz grid from the sprite's first command
struct Slots {
    i64 step{-1};  // the last grid frame played (-1: none)
    f32 scale{1.f};
    vec2 vectorScale{1.f};
    vec2 pos{0.f};

    // one frame: the S or V that comes first in its phase (S on equal times) sets its own value; for M, MX and MY the
    // running ones each set theirs (in order of time, then M, MX, MY), then the finished and the ones to come where
    // nothing set them yet, an M only if neither M, MX nor MY did
    void play(const Picks &p, f64 time) {
        const auto key = [](const auto &at) { return std::pair{at.cmd->start + at.offset, at.cmd->end + at.offset}; };

        const auto &s = p.scale;
        const auto &v = p.vectorScale;
        if(s.running.cmd || v.running.cmd) {
            if(s.running.cmd && (!v.running.cmd || key(s.running) <= key(v.running))) {
                this->scale = Pick<f32>::eased(s.running, time);
            } else {
                this->vectorScale = Pick<vec2>::eased(v.running, time);
            }
        } else if(s.past.cmd || v.past.cmd) {
            if(s.past.cmd && (!v.past.cmd || key(s.past) > key(v.past))) {
                this->scale = s.past.cmd->to;
            } else {
                this->vectorScale = v.past.cmd->to;
            }
        } else if(s.future.cmd || v.future.cmd) {
            if(s.future.cmd && (!v.future.cmd || key(s.future) <= key(v.future))) {
                this->scale = s.future.cmd->from;
            } else {
                this->vectorScale = v.future.cmd->from;
            }
        }

        // M, MX and MY: each kind's pick per phase, in order of time, then M, MX, MY
        struct Move {
            std::pair<f64, f64> key{INF, INF};  // (unused slots sort last)
            u8 kind{};
            vec2 value{};  // (MX's in x, MY's in y)
        };
        struct Moves {
            std::array<Move, 3> list;
            uSz count{0};

            [[nodiscard]] Mc::span<Move> sorted() {
                Mc::ranges::sort(this->list, {}, [](const Move &m) { return std::pair{m.key, m.kind}; });
                return {this->list.data(), this->count};
            }
        };
        Moves running, past, future;
        const auto add = [&]<typename T>(const Pick<T> &pick, u8 kind) {
            const auto both = [kind](T v) {
                if constexpr(std::is_same_v<T, vec2>) {
                    (void)kind;
                    return v;
                } else {
                    return kind == 1 ? vec2{v, 0.f} : vec2{0.f, v};
                }
            };
            if(pick.running.cmd) {
                running.list[running.count++] = {key(pick.running), kind, both(Pick<T>::eased(pick.running, time))};
            }
            if(pick.past.cmd) past.list[past.count++] = {key(pick.past), kind, both(pick.past.cmd->to)};
            if(pick.future.cmd) future.list[future.count++] = {key(pick.future), kind, both(pick.future.cmd->from)};
        };
        add(p.move, 0), add(p.x, 1), add(p.y, 2);

        std::array<bool, 3> set{};
        const auto apply = [&](const Move &m) {
            if(m.kind != 2) this->pos.x = m.value.x;
            if(m.kind != 1) this->pos.y = m.value.y;
            set[m.kind] = true;
        };
        // (an M only where none of the three applied, an MX or MY where its own kind didn't)
        const auto open = [&set](const Move &m) { return m.kind == 0 ? !set[0] && !set[1] && !set[2] : !set[m.kind]; };
        for(const Move &m : running.sorted()) apply(m);
        const auto finished = past.sorted();
        for(auto it = finished.rbegin(); it != finished.rend(); ++it) {
            if(open(*it)) apply(*it);
        }
        for(const Move &m : future.sorted()) {
            if(open(m)) apply(m);
        }
    }
};

// how opacity is drawn: as a byte of its value times 255, wrapping around (2 is nearly opaque, -0.06 mostly visible)
f32 drawnOpacity(f32 alpha) {
    const f32 byte = alpha * 255.f;
    if(!(std::abs(byte) < 2147483648.f)) return 0.f;  // (NaN and what doesn't fit an i32)
    return (f32)((i32)byte & 0xFF) / 255.f;
}

// a finite number (generators write NaN for values they couldn't work out)
template <typename T>
bool readNumber(std::string_view s, T &out) {
    return Parsing::strto_s(s, out) && std::isfinite(out);
}

// extra generous path handling, as it needs to be for some storyboards
// TODO: this logic is duplicated in various ways in multiple places
std::string cleanPath(std::string_view s) {
    s = SString::trimmed(s);
    if(s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    std::string path{s};
    File::normalizeSlashes(path, '\\', '/');
    return path;
}

std::optional<Layer> parseLayer(std::string_view s) {
    s = SString::trimmed(s);
    static constexpr std::array<std::pair<std::string_view, Layer>, 5> names{{
        {"Background", Layer::BACKGROUND},
        {"Fail", Layer::FAIL},
        {"Pass", Layer::PASS},
        {"Foreground", Layer::FOREGROUND},
        {"Overlay", Layer::OVERLAY},
    }};
    for(const auto &[name, layer] : names) {
        if(SString::strcase_equal(s, name)) return layer;
    }
    if(i32 n; Parsing::strto_s(s, n) && n >= 0 && n < (i32)Layer::COUNT) return (Layer)n;
    return std::nullopt;
}

// where on the image its position is, as a fraction of its size
std::optional<vec2> parseOrigin(std::string_view s) {
    s = SString::trimmed(s);
    static constexpr std::array<std::pair<std::string_view, vec2>, 10> names{{
        {"TopLeft", {0.f, 0.f}},
        {"Centre", {0.5f, 0.5f}},
        {"CentreLeft", {0.f, 0.5f}},
        {"TopRight", {1.f, 0.f}},
        {"BottomCentre", {0.5f, 1.f}},
        {"TopCentre", {0.5f, 0.f}},
        {"Custom", {0.f, 0.f}},  // TopLeft
        {"CentreRight", {1.f, 0.5f}},
        {"BottomLeft", {0.f, 1.f}},
        {"BottomRight", {1.f, 1.f}},
    }};
    for(const auto &[name, origin] : names) {
        if(SString::strcase_equal(s, name)) return origin;
    }
    if(i32 n; Parsing::strto_s(s, n) && n >= 0 && n < (i32)names.size()) return names[n].second;
    return std::nullopt;
}

// HitSound[set][set][addition][index]
// see https://osu.ppy.sh/wiki/en/Storyboard/Scripting/Compound_Commands
std::optional<TriggerCondition> parseTriggerCondition(std::string_view s) {
    using Kind = TriggerCondition::Kind;
    s = SString::trimmed(s);
    if(s == "Passing") return TriggerCondition{.kind = Kind::PASSING};
    if(s == "Failing") return TriggerCondition{.kind = Kind::FAILING};
    if(s == "HitObjectHit") return TriggerCondition{.kind = Kind::HIT_OBJECT_HIT};

    constexpr std::string_view prefix{"HitSound"};
    if(s.size() < prefix.size() || !SString::strcase_equal(s.substr(0, prefix.size()), prefix)) return std::nullopt;
    s.remove_prefix(prefix.size());

    // take the next word of `words` that is at the start of `s`
    const auto take = [&s](Mc::span<const std::string_view> words) -> std::optional<u8> {
        for(uSz i = 0; i < words.size(); i++) {
            if(s.size() >= words[i].size() && SString::strcase_equal(s.substr(0, words[i].size()), words[i])) {
                s.remove_prefix(words[i].size());
                return (u8)i;
            }
        }
        return std::nullopt;
    };

    static constexpr std::array<std::string_view, 4> sets{"All", "Normal", "Soft", "Drum"};
    static constexpr std::array<std::string_view, 3> additions{"Whistle", "Finish", "Clap"};
    const auto set1 = take(sets);
    const auto set2 = set1 ? take(sets) : std::nullopt;
    const auto addition = take(additions);

    TriggerCondition condition{.kind = Kind::HIT_SOUND};
    if(i32 index; !s.empty()) {
        if(!Parsing::strto_s(s, index)) return std::nullopt;
        condition.index = index;
    }

    // with only one set and an addition, the set is the addition's
    const bool set1IsAddition = set1 && !set2 && addition;
    // "All" == no filter
    const auto filter = [](std::optional<u8> set) {
        return set && *set > 0 ? std::optional<u8>{(u8)(*set - 1)} : std::nullopt;
    };
    condition.normalSet = filter(set1IsAddition ? set2 : set1);
    condition.additionSet = filter(set1IsAddition ? set1 : set2);
    condition.additions = addition ? (u8)(1 << *addition) : (u8)0;
    return condition;
}

// get all files of a folder, recursively
// TODO: implement recursive directory listing in File::getDirectoryEntries directly instead of reimplementing it everywhere
Hash::unstable_ncase_stringmap<std::string> listFolder(std::string_view folder) {
    Hash::unstable_ncase_stringmap<std::string> files;
    std::vector<std::pair<std::string, int>> pending{{"", 0}};
    std::vector<File::DirEntry> entries;
    while(!pending.empty()) {
        auto [dir, depth] = std::move(pending.back());
        pending.pop_back();
        entries.clear();
        if(!File::getDirectoryEntries(fmt::format("{}{}", folder, dir), File::DirContents::ALL, entries, false)) {
            continue;
        }
        for(auto &entry : entries) {
            std::string path = dir + entry.name;
            if(entry.type == File::FILETYPE::FOLDER) {
                // storyboards nest their assets a few folders deep, but no deeper than this
                if(depth < 8) pending.emplace_back(path + '/', depth + 1);
            } else {
                files.emplace(path, path);
            }
        }
    }
    return files;
}

}  // namespace

struct Storyboard::Impl {
    std::string folder;  // with a trailing slash
    std::string backgroundFile;
    vec2 backgroundOffset{0.f, 0.f};
    bool widescreen{false};
    bool useSkinSprites{false};

    std::vector<Sprite> sprites;
    Lists lists;
    std::vector<std::string> spritePaths;
    std::vector<u32> byStart;     // the sprites in order of their start
    std::vector<Sample> samples;  // sorted by time
    MD5Hash osbHash;
    bool hasOsb{false};

    // how long a play shows the storyboard: every command line's start and end as written (loop and trigger commands
    // at their relative times, without repetitions) and every sample
    f64 spanStart{INF};
    f64 spanEnd{-INF};

    // for loading
    struct ImageFile {
        std::string path;
        f32 scale;  // (0.5 for a skin's @2x image)
    };
    std::vector<ImageFile> imageFiles;
    std::vector<u32> frameFiles;
    std::vector<std::string> sampleFiles;
    std::vector<std::pair<std::string, std::string>> used;

    // once loaded
    struct Frame {
        const Image *image;
        f32 scale;
    };
    std::vector<Frame> frames;
    std::vector<Image *> images;
    std::vector<Sound *> sounds;
    Mc::unique_ptr<VertexArrayObject> quads;  // the sprites drawn since the last image or blend mode change
    std::optional<Async::Future<MD5Hash>> hashing;
    std::optional<MD5Hash> hash;

    // once played
    f64 time{-INF};
    bool passing{true};
    std::vector<std::vector<FiredTrigger>> fired;  // of the sprites with triggers
    std::vector<u32> triggered;                    // those sprites
    std::vector<Slots> slots;                      // of the sprites that have them, as of the last update()
    // as of the last update(): how many of byStart have started, and the live sprites of each layer in drawing order
    uSz started{0};
    std::array<std::vector<u32>, (uSz)Layer::COUNT> live;

    void finish();
    void resolveFiles(Mc::span<const std::string> skinDirs);

    // fn(group, add) for each sprite group at `time` (with the triggers fired by then), where add(pick, list) puts
    // one property list from the group into the pick for that property
    template <typename Fn>
    void eachGroup(u32 index, f64 time, Fn &&fn) const;
    // what each property goes by at `time`
    [[nodiscard]] Picks picksAt(u32 index, f64 time) const;
    // a sprite's slots, played on from where they are to the last grid frame by `time` (from the start when they're
    // past it)
    void playTo(u32 index, Slots &slots, f64 time) const;
    // with `visibleOnly`, nothing for a sprite drawn fully transparent
    [[nodiscard]] std::optional<SpriteState> stateAt(u32 index, f64 time, bool visibleOnly) const;

    void fire(TriggerCondition::Kind kind, const HitSound *sound, f64 time);
};

namespace {
// reads a storyboard's files into it, the .osu's first (its variables carry over to the .osb)
struct StoryboardParser {
    Storyboard::Impl &sb;
    std::vector<std::pair<std::string, std::string>> variables{};
    i32 version{14};
    Hash::unstable_ncase_stringmap<u32> paths{};
    // where the next command goes: a sprite's own commands, or those of the loop or trigger in `nested`
    Sprite *sprite{nullptr};
    GroupBuilder *group{nullptr};
    GroupBuilder own{}, nestedCmds{};
    std::variant<std::monostate, Loop, Trigger> nested{};
    std::vector<std::string_view> fields{};

    void file(std::string_view file, bool isOsu);
    void eventLine(std::string_view line);
    void endNested();
    void endSprite();
};

void StoryboardParser::endNested() {
    std::visit(
        [this]<typename T>(T &nested) {
            if constexpr(!std::is_same_v<T, std::monostate>) {
                nested.cmds = this->nestedCmds.build(this->sb.lists);
                if(nested.cmds.empty()) return;
                List<T> *list;
                if constexpr(std::is_same_v<T, Loop>) {
                    list = &this->sprite->loops;
                } else {
                    list = &this->sprite->triggers;
                }
                auto &all = this->sb.lists.of<T>();
                if(list->empty()) list->first = (u32)all.size();
                all.push_back(nested);
                list->count++;
            }
        },
        this->nested);
    this->nested = std::monostate{};
}

void StoryboardParser::endSprite() {
    if(this->sprite) {
        this->endNested();
        Sprite &sprite = *this->sprite;
        sprite.cmds = this->own.build(this->sb.lists);
        // only what has something to do is drawn
        if(sprite.cmds.empty() && sprite.loops.empty() && sprite.triggers.empty()) this->sb.sprites.pop_back();
    }
    this->sprite = nullptr;
    this->group = nullptr;
}

void StoryboardParser::file(std::string_view file, bool isOsu) {
    const BeatmapFile osu{file};
    // .osb files have no version, they're read as the latest one
    this->version = isOsu ? osu.getVersion().value_or(14) : 14;

    auto &variables = this->variables;
    for(const auto &section : osu.getSections()) {
        const bool isVariables = section.name == "Variables";
        if(!isVariables && section.readAs != BeatmapFile::SectionKind::EVENTS &&
           section.readAs != BeatmapFile::SectionKind::GENERAL) {
            continue;
        }

        for(std::string_view line : SString::split_newlines(section.body)) {
            if(line.ends_with('\r')) line.remove_suffix(1);
            if(SString::is_wspace_only(line) || SString::is_comment(line)) continue;

            if(isVariables) {
                const uSz eq = line.find('=');
                if(eq == std::string_view::npos) continue;
                const std::string_view name = SString::trimmed(line.substr(0, eq));
                if(!name.starts_with('$')) continue;
                std::string value{SString::trimmed(line.substr(eq + 1))};
                if(auto it = Mc::ranges::find(variables, name, &std::pair<std::string, std::string>::first);
                   it != variables.end()) {
                    it->second = std::move(value);
                } else {
                    variables.emplace_back(name, std::move(value));
                }
            } else if(section.readAs == BeatmapFile::SectionKind::GENERAL) {
                if(BeatmapFile::KeyValue kv; BeatmapFile::parse(line, kv)) {
                    if(kv.key == "UseSkinSprites") this->sb.useSkinSprites = kv.value == "1";
                    if(kv.key == "WidescreenStoryboard") this->sb.widescreen = kv.value == "1";
                }
            } else if(line.contains('$') && !variables.empty()) {
                std::string substituted{line};
                for(const auto &[name, value] : variables) {
                    for(uSz pos = 0; (pos = substituted.find(name, pos)) != std::string::npos; pos += value.size()) {
                        substituted.replace(pos, name.size(), value);
                    }
                }
                this->eventLine(substituted);
            } else {
                this->eventLine(line);
            }
        }
    }
    this->endSprite();
}

// absolute hell
void StoryboardParser::eventLine(std::string_view line) {
    auto &fields = this->fields;
    // strip out comments from commands
    if(const uSz comment = line.find("//"); comment != std::string_view::npos) line = line.substr(0, comment);

    uSz depth = 0;
    while(depth < line.size() && (line[depth] == ' ' || line[depth] == '_')) depth++;
    line.remove_prefix(depth);

    SString::split(fields, line, ',');
    if(fields.empty()) return;

    if(depth == 0) {
        this->endSprite();

        const std::string_view type = SString::trimmed(fields[0]);
        if(type == "Background" || type == "0") {
            if(f32 x, y; fields.size() > 4 && readNumber(fields[3], x) && readNumber(fields[4], y)) {
                this->sb.backgroundOffset = {x, y};
            }
        } else if(type == "Sprite" || type == "4" || type == "Animation" || type == "6") {
            const bool animation = type == "Animation" || type == "6";
            if(fields.size() < (animation ? 8u : 6u)) return;
            const auto layer = parseLayer(fields[1]);
            const auto origin = parseOrigin(fields[2]);
            f32 x, y;
            if(!layer || !origin || !readNumber(fields[4], x) || !readNumber(fields[5], y)) return;

            Sprite sprite{.layer = *layer, .origin = *origin, .pos = {x, y}};
            if(animation) {
                i32 frameCount;
                f64 frameDelay;
                if(!Parsing::strto_s(fields[6], frameCount) || !readNumber(fields[7], frameDelay) || frameCount <= 0) {
                    return;
                }
                if(this->version < 6) frameDelay = std::round(0.015 * frameDelay) * 1.186 * (1000.0 / 60.0);
                sprite.frameCount = (u32)frameCount;
                sprite.frameDelay = frameDelay;
                sprite.loopForever = fields.size() <= 8 ||
                                     (SString::trimmed(fields[8]) != "LoopOnce" && SString::trimmed(fields[8]) != "1");
            }
            std::string path = cleanPath(fields[3]);
            const auto [known, added] = this->paths.try_emplace(path, (u32)this->sb.spritePaths.size());
            if(added) this->sb.spritePaths.push_back(std::move(path));
            sprite.path = known->second;
            this->sb.sprites.push_back(sprite);
            this->sprite = &this->sb.sprites.back();
        } else if(type == "Sample" || type == "5") {
            f64 time;
            const auto layer = fields.size() >= 4 ? parseLayer(fields[2]) : std::nullopt;
            if(!layer || !readNumber(fields[1], time)) return;
            f32 volume = 100.f;
            if(fields.size() > 4) (void)readNumber(fields[4], volume);
            this->sb.samples.push_back({.time = time,
                                        .layer = *layer,
                                        .path = cleanPath(fields[3]),
                                        .volume = Mc::clamp(volume, 0.f, 100.f) / 100.f});
            this->sb.spanStart = Mc::min(this->sb.spanStart, time);
            this->sb.spanEnd = Mc::max(this->sb.spanEnd, time);
        }
        return;
    }

    if(!this->sprite) return;
    if(depth < 2) {
        this->endNested();
        this->group = &this->own;
    }

    const std::string_view type = SString::trimmed(fields[0]);
    if(type == "L") {
        f64 start;
        i32 count;
        if(fields.size() < 3 || !readNumber(fields[1], start) || !Parsing::strto_s(fields[2], count)) return;
        this->endNested();
        this->nested = Loop{.start = start, .iterations = Mc::max(count, 1), .cmds = {}};
        this->group = &this->nestedCmds;
        return;
    }
    if(type == "T") {
        const auto condition = fields.size() >= 2 ? parseTriggerCondition(fields[1]) : std::nullopt;
        this->endNested();
        if(!condition) {
            this->group = nullptr;
            return;
        }
        f64 start = -INF, end = INF;
        i32 groupNumber = 0;
        if(fields.size() > 2) (void)readNumber(fields[2], start);
        if(fields.size() > 3) (void)readNumber(fields[3], end);
        if(fields.size() > 4) (void)Parsing::strto_s(fields[4], groupNumber);
        this->nested =
            Trigger{.condition = *condition, .start = start, .end = end, .groupNumber = groupNumber, .cmds = {}};
        this->group = &this->nestedCmds;
        return;
    }

    GroupBuilder *group = this->group;
    if(!group || fields.size() < 5) return;

    i32 easing;
    f64 start, end;
    if(!Parsing::strto_s(fields[1], easing) || !readNumber(fields[2], start)) return;
    if(SString::trimmed(fields[3]).empty()) {
        end = start;
    } else if(!readNumber(fields[3], end)) {
        return;
    }
    this->sb.spanStart = Mc::min(this->sb.spanStart, start);
    this->sb.spanEnd = Mc::max(this->sb.spanEnd, end);
    const Ease ease = easing >= 0 && easing < (i32)Ease::COUNT ? (Ease)easing : Ease::Linear;

    if(type == "P") {
        const std::string_view param = SString::trimmed(fields[4]);
        const Command<bool> cmd{.start = start, .end = end, .from = true, .to = start == end, .easing = ease};
        if(param == "H") {
            group->add(group->flipH, cmd);
            this->sprite->instantFlipH |= start == end;
        } else if(param == "V") {
            group->add(group->flipV, cmd);
            this->sprite->instantFlipV |= start == end;
        } else if(param == "A") {
            group->add(group->additive, cmd);
            this->sprite->instantAdditive |= start == end;
        }
        return;
    }

    const auto values = Mc::span{fields}.subspan(4);
    const auto commands = [&]<typename T>(std::vector<Command<T>> &list, uSz arity, auto read) {
        T from;
        if(values.size() < arity || !read(values.subspan(0, arity), from)) return;

        // https://osu.ppy.sh/wiki/en/Storyboard/Scripting/Shorthand
        const f64 duration = Mc::max(end - start, 0.0);
        const uSz before = list.size();
        const f64 groupStart = group->start, groupEnd = group->end;
        for(uSz i = arity; i + arity <= values.size(); i += arity) {
            T to;
            if(!read(values.subspan(i, arity), to)) {
                // (one invalid value drops the whole line)
                list.resize(before);
                group->start = groupStart, group->end = groupEnd;
                return;
            }
            const f64 offset = duration * (f64)(i / arity - 1);
            group->add(
                list, Command<T>{.start = start + offset, .end = end + offset, .from = from, .to = to, .easing = ease});
            from = to;
        }
        if(list.size() == before) {
            group->add(list, Command<T>{.start = start, .end = end, .from = from, .to = from, .easing = ease});
        }
    };
    const auto one = [](Mc::span<const std::string_view> v, f32 &out) { return readNumber(v[0], out); };
    const auto two = [](Mc::span<const std::string_view> v, vec2 &out) {
        return readNumber(v[0], out.x) && readNumber(v[1], out.y);
    };

    if(type == "F") {
        commands(group->alpha, 1, one);
    } else if(type == "S") {
        commands(group->scale, 1, one);
    } else if(type == "R") {
        commands(group->rotation, 1, one);
    } else if(type == "MX") {
        commands(group->x, 1, one);
    } else if(type == "MY") {
        commands(group->y, 1, one);
    } else if(type == "V") {
        commands(group->vectorScale, 2, two);
    } else if(type == "M") {
        commands(group->move, 2, two);
    } else if(type == "C") {
        commands(group->colour, 3, [](Mc::span<const std::string_view> v, vec3 &out) {
            if(!readNumber(v[0], out.x) || !readNumber(v[1], out.y) || !readNumber(v[2], out.z)) return false;
            out /= 255.f;
            return true;
        });
    }
}
}  // namespace

void Storyboard::Impl::finish() {
    for(u32 i = 0; i < this->sprites.size(); i++) {
        Sprite &sprite = this->sprites[i];
        const auto loops = this->lists[sprite.loops];

        f64 earliest = sprite.cmds.start;
        f64 end = sprite.cmds.end;
        for(const auto &loop : loops) {
            earliest = Mc::min(earliest, loop.start + loop.cmds.start);
            end = Mc::max(end, loop.start + loop.cmds.start + loop.duration() * loop.iterations);
        }
        sprite.earliestCommand = earliest;
        sprite.start = earliest;
        sprite.end = end;

        // a sprite with triggers is there all along: they may fire any time, even before or after its own commands
        if(!sprite.triggers.empty()) {
            sprite.start = -INF;
            sprite.end = INF;
        }

        const auto visible = [](f32 alpha) { return drawnOpacity(alpha) > 0.f; };
        std::vector<std::pair<f64, const Command<f32> *>> alphas;  // (startTime, cmd)
        const auto collectAlphas = [&](Mc::span<const Command<f32>> cmds, f64 offset) {
            for(const auto &cmd : cmds) {
                alphas.emplace_back(cmd.start + offset, &cmd);
                if(visible(cmd.from) || visible(cmd.to)) break;
            }
        };
        collectAlphas(this->lists[sprite.cmds.alpha], 0.0);
        for(const auto &loop : loops) collectAlphas(this->lists[loop.cmds.alpha], loop.start);
        if(!alphas.empty() && sprite.triggers.empty()) {
            const auto first = Mc::ranges::min_element(alphas, {}, &std::pair<f64, const Command<f32> *>::first);
            f64 firstVisible = INF;
            for(const auto &[start, cmd] : alphas) {
                if(visible(cmd->from) || visible(cmd->to)) firstVisible = Mc::min(firstVisible, start);
            }
            if(!visible(first->second->from) && firstVisible < INF) sprite.start = firstVisible;
        }

        // it ends with its last F (in the last loop iteration) when the value it leaves is transparent
        if(!alphas.empty() && sprite.triggers.empty()) {
            Pick<f32> last;
            f64 fadeEnd = -INF;
            const auto add = [&](Mc::span<const Command<f32>> cmds, f64 offset) {
                if(cmds.empty()) return;
                last.sorted(cmds, offset, INF);
                fadeEnd = Mc::max(fadeEnd, cmds.back().reach + offset);
            };
            add(this->lists[sprite.cmds.alpha], 0.0);
            for(const auto &loop : loops) {
                add(this->lists[loop.cmds.alpha], loop.start + loop.duration() * (loop.iterations - 1));
            }
            if(!visible(last.past.cmd->to)) sprite.end = Mc::min(sprite.end, fadeEnd);
        }

        bool s = false, v = false, m = false, xy = false;
        const auto has = [&](const Group &g) {
            s |= !g.scale.empty(), v |= !g.vectorScale.empty(), m |= !g.move.empty();
            xy |= !g.x.empty() || !g.y.empty();
        };
        has(sprite.cmds);
        for(const auto &loop : loops) has(loop.cmds);
        for(const auto &trigger : this->lists[sprite.triggers]) has(trigger.cmds);
        if((s && v) || (m && xy)) {
            sprite.slots = (u32)this->slots.size();
            this->slots.push_back({.pos = sprite.pos});
        }
        if(!sprite.triggers.empty()) {
            sprite.fired = (u32)this->fired.size();
            this->fired.emplace_back();
            this->triggered.push_back(i);
        }

        this->byStart.push_back(i);
    }

    Mc::ranges::stable_sort(this->byStart, {}, [this](u32 i) { return this->sprites[i].start; });
    Mc::ranges::stable_sort(this->samples, {}, &Sample::time);
}

void Storyboard::Impl::resolveFiles(Mc::span<const std::string> skinDirs) {
    const auto files = this->folder.empty() ? Hash::unstable_ncase_stringmap<std::string>{} : listFolder(this->folder);

    // the set's file a script names (case-insensitive), else the name with one of `extensions` instead of its own:
    // for a name without one (old storyboards leave it out), or for any name that isn't there with `replace`
    const auto resolve = [&files](std::string_view path, Mc::span<const std::string_view> extensions,
                                  bool replace) -> std::string {
        if(path.empty() || path.starts_with('/') ||
           Mc::ranges::any_of(SString::split(path, '/'), [](std::string_view part) { return part == ".."; })) {
            return {};
        }
        if(const auto it = files.find(path); it != files.end()) return it->second;

        const uSz dot = path.rfind('.');
        const bool hasExtension = dot != std::string_view::npos && !path.substr(dot).contains('/');
        if(hasExtension && !replace) return {};
        const std::string_view stem = hasExtension ? path.substr(0, dot) : path;
        for(const std::string_view ext : extensions) {
            if(const auto it = files.find(fmt::format("{}{}", stem, ext)); it != files.end()) return it->second;
        }
        return {};
    };
    static constexpr std::array<std::string_view, 3> imageExtensions{".png", ".jpg", ".jpeg"};
    static constexpr std::array<std::string_view, 3> sampleExtensions{".wav", ".ogg", ".mp3"};

    // the set's image, else with UseSkinSprites the skin's as the skin loads its own elements (an @2x one first)
    const auto findSkinImage = [&](const std::string &path) -> std::optional<ImageFile> {
        if(!this->useSkinSprites) return std::nullopt;
        const std::string name = path.substr(path.rfind('/') + 1).contains('.') ? path : path + ".png";
        const uSz dot = name.rfind('.');
        for(const auto &dir : skinDirs) {
            if(std::string hd = fmt::format("{}{}@2x{}", dir, std::string_view{name}.substr(0, dot),
                                            std::string_view{name}.substr(dot));
               cv::skin_hd.getBool() && File::existsCaseInsensitive(hd) == File::FILETYPE::FILE) {
                return ImageFile{.path = std::move(hd), .scale = 0.5f};
            }
            if(std::string file = dir + name; File::existsCaseInsensitive(file) == File::FILETYPE::FILE) {
                return ImageFile{.path = std::move(file), .scale = 1.f};
            }
        }
        return std::nullopt;
    };

    Hash::unstable_ncase_stringmap<u32> knownImages;
    const auto findImage = [&](const std::string &path) -> u32 {
        if(const auto it = knownImages.find(path); it != knownImages.end()) return it->second;
        const std::string inFolder = resolve(path, imageExtensions, false);
        this->used.emplace_back(SString::to_lower(path), inFolder);
        auto file = inFolder.empty() ? findSkinImage(path) : ImageFile{.path = this->folder + inFolder, .scale = 1.f};

        u32 index = NO_FILE;
        if(file) {
            index = (u32)this->imageFiles.size();
            this->imageFiles.push_back(std::move(*file));
        }
        knownImages.emplace(path, index);
        return index;
    };

    for(auto &sprite : this->sprites) {
        const std::string &path = this->spritePaths[sprite.path];
        sprite.firstImage = (u32)this->frameFiles.size();
        if(sprite.frameCount == 0) {
            this->frameFiles.push_back(findImage(path));
            continue;
        }
        const uSz slash = path.rfind('/');
        const uSz dot = path.rfind('.');
        const uSz numberAt =
            dot != std::string::npos && (slash == std::string::npos || dot > slash) ? dot : path.size();
        for(u32 i = 0; i < sprite.frameCount; i++) {
            std::string framePath = path;
            framePath.insert(numberAt, std::to_string(i));
            this->frameFiles.push_back(findImage(framePath));
        }
    }

    // (drawn from the map's own background, but part of what the storyboard shows)
    if(!this->backgroundFile.empty()) {
        this->used.emplace_back(SString::to_lower(this->backgroundFile),
                                resolve(this->backgroundFile, imageExtensions, false));
    }

    Hash::unstable_ncase_stringmap<u32> knownSamples;
    for(auto &sample : this->samples) {
        if(const auto it = knownSamples.find(sample.path); it != knownSamples.end()) {
            sample.sound = it->second;
            continue;
        }
        std::string inFolder = resolve(sample.path, sampleExtensions, true);
        this->used.emplace_back(SString::to_lower(sample.path), inFolder);
        sample.sound = (u32)this->sampleFiles.size();
        this->sampleFiles.push_back(inFolder.empty() ? std::string{} : this->folder + inFolder);
        knownSamples.emplace(sample.path, sample.sound);
    }
}

template <typename Fn>
void Storyboard::Impl::eachGroup(u32 index, f64 time, Fn &&fn) const {
    const Sprite &sprite = this->sprites[index];
    fn(sprite.cmds, [&](auto &pick, const auto &cmds) { pick.sorted(this->lists[cmds], 0.0, time); });
    for(const auto &loop : this->lists[sprite.loops]) {
        // each command repeats on its own: by now, the ones that started iteration k (counted from the loop's first
        // command) are on it, the others still on k - 1; before the loop they're all on the first, after it on the last
        const f64 duration = loop.duration();
        const f64 k = duration > 0.0 ? std::floor((time - loop.start - loop.cmds.start) / duration) : 0.0;
        const f64 iteration = Mc::clamp(k, 0.0, (f64)(loop.iterations - 1));
        const f64 current = loop.start + duration * iteration;
        const f64 split = iteration == k && k > 0.0 ? time - current : INF;
        fn(loop.cmds, [&](auto &pick, const auto &cmds) {
            pick.loop(this->lists[cmds], current, current - duration, split, time);
        });
    }
    for(const auto &fired : sprite.fired == NO_INDEX ? Mc::span<const FiredTrigger>{} : this->fired[sprite.fired]) {
        if(fired.time > time) continue;
        fn(this->lists[sprite.triggers][fired.trigger].cmds,
           [&](auto &pick, const auto &cmds) { pick.sorted(this->lists[cmds], fired.time, time); });
    }
}

Picks Storyboard::Impl::picksAt(u32 index, f64 time) const {
    Picks picks;
    this->eachGroup(index, time, [&picks](const Group &group, const auto &add) { picks.each(group, add); });
    return picks;
}

void Storyboard::Impl::playTo(u32 index, Slots &slots, f64 time) const {
    const Sprite &sprite = this->sprites[index];
    const f64 first = std::isfinite(sprite.earliestCommand) ? sprite.earliestCommand : 0.0;
    if(slots.step >= 0 && first + SLOT_STEP * (f64)slots.step > time) slots = Slots{.pos = sprite.pos};
    for(i64 step = slots.step + 1; first + SLOT_STEP * (f64)step <= time; step++) {
        const f64 at = first + SLOT_STEP * (f64)step;
        slots.play(this->picksAt(index, at), at);
        slots.step = step;
    }
}

std::optional<Storyboard::SpriteState> Storyboard::Impl::stateAt(u32 index, f64 time, bool visibleOnly) const {
    const Sprite &sprite = this->sprites[index];
    if(!sprite.isLive(time)) return std::nullopt;

    // a sprite with triggers shows nothing until a command sets its opacity
    const auto opacity = [&](const Pick<f32> &alpha) {
        return drawnOpacity(alpha.value(time).value_or(sprite.triggers.empty() ? 1.f : 0.f));
    };
    if(visibleOnly) {
        Pick<f32> alpha;
        this->eachGroup(index, time, [&alpha](const Group &group, const auto &add) { add(alpha, group.alpha); });
        if(opacity(alpha) == 0.f) return std::nullopt;
    }

    const Picks picks = this->picksAt(index, time);
    vec2 pos, scale;
    if(sprite.slots != NO_INDEX) {
        // (update() keeps them at the last grid frame before now)
        Slots slots = this->slots[sprite.slots];
        this->playTo(index, slots, time);
        slots.play(picks, time);
        pos = slots.pos;
        scale = slots.vectorScale * Mc::max(slots.scale, 0.f);
    } else {
        const auto move = picks.move.value(time);
        pos =
            move ? *move : vec2{picks.x.value(time).value_or(sprite.pos.x), picks.y.value(time).value_or(sprite.pos.y)};
        scale = picks.vectorScale.value(time).value_or(vec2{1.f}) * Mc::max(picks.scale.value(time).value_or(1.f), 0.f);
    }

    SpriteState state{
        .pos = pos,
        .scale = scale,
        .rotation = picks.rotation.value(time).value_or(0.f),
        .colour = picks.colour.value(time).value_or(vec3{1.f}),
        .alpha = opacity(picks.alpha),
        .flipH = picks.flipH.parameter(sprite.instantFlipH),
        .flipV = picks.flipV.parameter(sprite.instantFlipV),
        .additive = picks.additive.parameter(sprite.instantAdditive),
        .frame = 0,
    };

    if(sprite.frameCount > 0 && sprite.frameDelay > 0.0) {
        const f64 since = std::isfinite(sprite.earliestCommand) ? time - sprite.earliestCommand : 0.0;
        const auto frame = (i64)std::floor(since / sprite.frameDelay);
        const auto count = (i64)sprite.frameCount;
        state.frame =
            (u32)(sprite.loopForever ? ((frame % count) + count) % count : Mc::clamp<i64>(frame, 0, count - 1));
    }
    return state;
}

void Storyboard::Impl::fire(TriggerCondition::Kind kind, const HitSound *sound, f64 time) {
    for(const u32 s : this->triggered) {
        const Sprite &sprite = this->sprites[s];
        const auto triggers = this->lists[sprite.triggers];
        for(u32 t = 0; t < triggers.size(); t++) {
            const Trigger &trigger = triggers[t];
            if(trigger.condition.kind != kind || time < trigger.start || time > trigger.end) continue;
            if(sound && !trigger.condition.matches(*sound)) continue;

            // a trigger that fires again starts over, and stops others of the same group
            auto &fired = this->fired[sprite.fired];
            std::erase_if(fired, [&](const FiredTrigger &f) {
                return f.trigger == t ||
                       (trigger.groupNumber != 0 && triggers[f.trigger].groupNumber == trigger.groupNumber);
            });
            fired.push_back({.trigger = t, .time = time});
        }
    }
}

Storyboard::Storyboard(std::string folder, std::string_view osuFile, std::string_view osbFile,
                       std::string backgroundFile, Mc::span<const std::string> skinDirs)
    : impl() {
    this->impl->folder = std::move(folder);
    if(!this->impl->folder.empty() && !this->impl->folder.ends_with('/')) this->impl->folder.push_back('/');
    this->impl->backgroundFile = std::move(backgroundFile);
    File::normalizeSlashes(this->impl->backgroundFile, '\\', '/');

    StoryboardParser parser{.sb = *this->impl};
    parser.file(osuFile, true);
    if(!osbFile.empty()) {
        this->impl->hasOsb = true;
        this->impl->osbHash = crypto::hash::md5(osbFile);
        parser.file(osbFile, false);
    }
    this->impl->finish();
    this->impl->resolveFiles(skinDirs);
}

Storyboard::~Storyboard() {
    for(Image *image : this->impl->images) {
        if(image) resourceManager->destroyResource(image);
    }
    for(Sound *sound : this->impl->sounds) {
        if(sound) resourceManager->destroyResource(sound);
    }
}

std::string Storyboard::findOsbFile(std::string_view folder, const BeatmapFile &osu) {
    std::vector<std::string> osbs;
    for(auto &file : Environment::getFilesInFolder(folder)) {
        if(file.size() > 4 && SString::strcase_equal(std::string_view{file}.substr(file.size() - 4), ".osb")) {
            osbs.push_back(std::move(file));
        }
    }
    if(osbs.empty()) return {};
    const auto metadata = [&osu](std::string_view key) {
        return osu.getValue(BeatmapFile::SectionKind::METADATA, key).value_or("");
    };
    const std::string expected =
        fmt::format("{} - {} ({}).osb", metadata("Artist"), metadata("Title"), metadata("Creator"));
    if(const auto it = Mc::ranges::find_if(osbs, [&](const auto &f) { return SString::strcase_equal(f, expected); });
       it != osbs.end()) {
        return *it;
    }
    return *Mc::ranges::min_element(osbs);
}

std::shared_ptr<const std::vector<u8>> Storyboard::extractFrom(const BeatmapFile &osu) {
    using Kind = BeatmapFile::SectionKind;
    std::string out = fmt::format("osu file format v{}\n", osu.getVersion().value_or(14));
    const auto values = [&](Kind kind, std::initializer_list<std::string_view> keys) {
        out += fmt::format("[{}]\n", BeatmapFile::sectionName(kind));
        for(const std::string_view key : keys) {
            if(const auto value = osu.getValue(kind, key)) out += fmt::format("{}:{}\n", key, *value);
        }
    };
    values(Kind::GENERAL, {"UseSkinSprites", "WidescreenStoryboard"});
    values(Kind::METADATA, {"Artist", "Title", "Creator"});

    BeatmapFile::Event event;
    for(const auto &section : osu.getSections()) {
        const bool isVariables = section.name == "Variables";
        if(!isVariables && section.readAs != Kind::EVENTS) continue;
        out += isVariables ? "[Variables]\n" : "[Events]\n";
        for(std::string_view line : SString::split_newlines(section.body)) {
            if(line.ends_with('\r')) line.remove_suffix(1);
            if(!isVariables && BeatmapFile::parse(line, event) && event.kind == BeatmapFile::Event::Kind::BREAK) {
                continue;
            }
            out += line;
            out += '\n';
        }
    }
    return std::make_shared<const std::vector<u8>>(out.begin(), out.end());
}

bool Storyboard::isEmpty() const { return this->impl->sprites.empty() && this->impl->samples.empty(); }
vec2 Storyboard::getBackgroundOffset() const { return this->impl->backgroundOffset; }
uSz Storyboard::getNumSprites() const { return this->impl->sprites.size(); }
uSz Storyboard::getNumSamples() const { return this->impl->samples.size(); }

bool Storyboard::replacesBackground() const {
    const auto &bg = this->impl->backgroundFile;
    if(bg.empty()) return false;
    return Mc::ranges::any_of(this->impl->sprites, [&](const Sprite &sprite) {
        return sprite.layer == Layer::BACKGROUND && SString::strcase_equal(this->impl->spritePaths[sprite.path], bg);
    });
}

std::optional<Storyboard::SpriteState> Storyboard::getSpriteState(uSz sprite, f64 time) const {
    if(sprite >= this->impl->sprites.size()) return std::nullopt;
    return this->impl->stateAt((u32)sprite, time, false);
}

std::pair<f64, f64> Storyboard::getSpriteSpan(uSz sprite) const {
    const Sprite &s = this->impl->sprites[sprite];
    return {s.start, s.end};
}

std::optional<std::pair<f64, f64>> Storyboard::getTimeSpan() const {
    if(this->impl->spanStart > this->impl->spanEnd) return std::nullopt;
    return std::pair{this->impl->spanStart, this->impl->spanEnd};
}

std::string_view Storyboard::getImageFile(uSz sprite, u32 frame) const {
    const u32 file = this->impl->frameFiles[this->impl->sprites[sprite].firstImage + frame];
    return file == NO_FILE ? std::string_view{} : this->impl->imageFiles[file].path;
}

std::string_view Storyboard::getSampleFile(uSz sample) const {
    return this->impl->sampleFiles[this->impl->samples[sample].sound];
}

void Storyboard::load(Load what) {
    Impl &sb = *this->impl;

    if(sb.frames.empty()) {
        sb.images.reserve(sb.imageFiles.size());
        for(const auto &file : sb.imageFiles) {
            resourceManager->requestNextLoadAsync();
            sb.images.push_back(resourceManager->loadImageAbsUnnamed(file.path));
        }
        sb.frames.reserve(sb.frameFiles.size());
        for(const u32 file : sb.frameFiles) {
            sb.frames.push_back(file == NO_FILE
                                    ? Impl::Frame{.image = nullptr, .scale = 1.f}
                                    : Impl::Frame{.image = sb.images[file], .scale = sb.imageFiles[file].scale});
        }
        sb.quads.reset(g->createVertexArrayObject(DrawPrimitive::QUADS, DrawUsageType::DYNAMIC, false));
    }

    if(what >= Load::SAMPLES && sb.sounds.empty()) {
        sb.sounds.reserve(sb.sampleFiles.size());
        for(const auto &file : sb.sampleFiles) {
            Sound *sound = nullptr;
            if(!file.empty()) {
                resourceManager->requestNextLoadAsync();
                sound = resourceManager->loadSoundAbs(file, "", false, true);
            }
            sb.sounds.push_back(sound);
        }
    }

    if(what < Load::HASH || sb.hashing || sb.hash) return;

    // no idea how stable generates the storyboard hash, claude picked this.
    // i don't think this matters much, no server is going to extract .oszs
    // and do a bunch of parsing when they can just look at the most used hash
    // on the leaderboard.
    std::vector<std::pair<std::string, std::string>> used = std::move(sb.used);
    Mc::ranges::sort(used);
    used.erase(Mc::ranges::unique(used), used.end());
    sb.hashing = Async::submit(
        [folder = sb.folder, used = std::move(used), osb = sb.hasOsb ? std::optional{sb.osbHash} : std::nullopt]() {
            std::string manifest = fmt::format("osb\t{}\n", osb ? osb->to_chars().string() : "-");
            for(const auto &[name, file] : used) {
                const auto md5 = file.empty() ? std::nullopt : crypto::hash::md5_file(folder + file);
                manifest += fmt::format("{}\t{}\n", name, md5 ? md5->to_chars().string() : "-");
            }
            return crypto::hash::md5(manifest);
        });
}

bool Storyboard::isReady() const {
    if(this->impl->hashing && !this->impl->hashing->is_ready()) return false;
    return Mc::ranges::none_of(this->impl->images,
                               [](const Image *i) { return i && resourceManager->isLoadingResource(i); }) &&
           Mc::ranges::none_of(this->impl->sounds,
                               [](const Sound *s) { return s && resourceManager->isLoadingResource(s); });
}

MD5Hash Storyboard::getHash() {
    Impl &sb = *this->impl;
    if(!sb.hash && sb.hashing) {
        sb.hash = sb.hashing->get();
        sb.hashing.reset();
    }
    return sb.hash.value_or(MD5Hash{});
}

void Storyboard::update(f64 time, bool passing, bool seeked) {
    Impl &sb = *this->impl;

    // the music time can go back a few ms when it's paused, which isn't a seek
    if(!seeked && time < sb.time && sb.time - time < 100.0) time = sb.time;

    // (the first update is where it starts, not a move)
    seeked |= sb.time == -INF || time < sb.time;

    if(seeked) {
        for(auto &fired : sb.fired) fired.clear();
        sb.started = 0;
        for(auto &live : sb.live) live.clear();
    } else if(time > sb.time) {
        // (a sample more than 400 ms late is left out: after a hitch they'd all play at once)
        for(auto it = sb.sounds.empty()
                          ? sb.samples.end()
                          : Mc::ranges::upper_bound(sb.samples, Mc::max(sb.time, time - 400.0), {}, &Sample::time);
            it != sb.samples.end() && it->time <= time; ++it) {
            if((it->layer == Layer::FAIL && passing) || (it->layer == Layer::PASS && !passing)) continue;
            if(Sound *sound = sb.sounds[it->sound]; sound && sound->isReady()) {
                soundEngine->play(sound, 0.f, 0.f, it->volume * cv::volume_effects.getFloat());
            }
        }
        if(passing != sb.passing) {
            sb.fire(passing ? TriggerCondition::Kind::PASSING : TriggerCondition::Kind::FAILING, nullptr, time);
        }
    }

    sb.time = time;
    sb.passing = passing;

    // the sprites that started since join their layer's live ones (appended, then merged back into drawing order),
    // the ones that ended leave
    std::array<uSz, (uSz)Layer::COUNT> before{};
    for(uSz layer = 0; layer < sb.live.size(); layer++) before[layer] = sb.live[layer].size();
    for(; sb.started < sb.byStart.size() && sb.sprites[sb.byStart[sb.started]].start <= time; sb.started++) {
        const u32 index = sb.byStart[sb.started];
        if(sb.sprites[index].end >= time) sb.live[(uSz)sb.sprites[index].layer].push_back(index);
    }
    for(uSz layer = 0; layer < sb.live.size(); layer++) {
        auto &live = sb.live[layer];
        const auto joined = live.begin() + (sSz)before[layer];
        Mc::sort(joined, live.end());
        Mc::inplace_merge(live.begin(), joined, live.end());
        std::erase_if(live, [&](u32 index) { return sb.sprites[index].end < time; });
        for(const u32 index : live) {
            if(const u32 slots = sb.sprites[index].slots; slots != NO_INDEX) sb.playTo(index, sb.slots[slots], time);
        }
    }
}

void Storyboard::onHitSound(HitSound sound, f64 time) {
    this->impl->fire(TriggerCondition::Kind::HIT_SOUND, &sound, time);
}

void Storyboard::onHit(Mc::span<const ResolvedHitSound> sounds, f64 time) {
    if(sounds.empty()) return;
    HitSound played{.normalSet = sounds[0].set, .additionSet = sounds[0].set, .additions = 0, .index = sounds[0].index};
    for(const auto &sound : sounds) {
        if(sound.hit == 0) {
            played.normalSet = sound.set;
        } else {
            played.additionSet = sound.set;
            played.additions |= (u8)(1 << (sound.hit - 1));
        }
    }
    this->onHitSound(played, time);
    this->impl->fire(TriggerCondition::Kind::HIT_OBJECT_HIT, nullptr, time);
}

void Storyboard::View::transform() const {
    g->translate(-this->pivot);
    g->scale(this->flipX ? -1.f : 1.f, this->flipY ? -1.f : 1.f);
    g->rotate(-this->rotation);
    g->translate(this->pivot);
}

McRect Storyboard::screenAround(vec2 playfieldOffset, f32 scale) {
    // osu! centers the playfield in the 640x480 storyboard area at (64, 48), then shifts it 8px down
    return McRect(playfieldOffset - vec2{64.f, 56.f} * scale, Osu::osuBaseResolution * scale);
}

void Storyboard::draw(Layer first, Layer last, const View &view) const {
    const Impl &sb = *this->impl;
    const McRect &screen = view.screen;

    // storyboards have a virtual 4:3 resolution of 640x480
    // but nothing stops a mapper from going further neg/pos to support 16:9
    const f32 scale = screen.getHeight() / Osu::osuBaseResolution.y;
    const vec2 topLeft{screen.getX() + (screen.getWidth() - Osu::osuBaseResolution.x * scale) / 2.f, screen.getY()};

    // where View::transform() puts a point
    const f32 radians = vec::radians(-view.rotation);
    const auto viewed = [&](vec2 p) {
        p = (p - view.pivot) * vec2{view.flipX ? -1.f : 1.f, view.flipY ? -1.f : 1.f};
        return view.pivot + vec2{p.x * std::cos(radians) - p.y * std::sin(radians),
                                 p.x * std::sin(radians) + p.y * std::cos(radians)};
    };
    // where a point in the storyboard area goes on the screen
    const vec2 areaOrigin = viewed(topLeft);
    const vec2 axisX = viewed(topLeft + vec2{scale, 0.f}) - areaOrigin;
    const vec2 axisY = viewed(topLeft + vec2{0.f, scale}) - areaOrigin;
    const auto onScreen = [&](vec2 p) { return areaOrigin + axisX * p.x + axisY * p.y; };

    // one that isn't made for widescreen shows only that area (axis-aligned: under playfield rotation, its bounds)
    if(!sb.widescreen) {
        vec2 low = areaOrigin, high = areaOrigin;
        for(const vec2 corner : {vec2{Osu::osuBaseResolution.x, 0.f}, vec2{0.f, Osu::osuBaseResolution.y},
                                 vec2{Osu::osuBaseResolution.x, Osu::osuBaseResolution.y}}) {
            const vec2 p = onScreen(corner);
            low = vec::min(low, p), high = vec::max(high, p);
        }
        g->pushClipRect(McRect{low, high - low});
    }

    // the quads are put together here and drawn in one go for each run of sprites with the same image and blending
    VertexArrayObject &quads = *sb.quads;
    const Image *batchImage = nullptr;
    bool batchAdditive = false;
    const auto flush = [&] {
        if(quads.getVertices().empty()) return;
        if(batchAdditive) g->setBlendMode(DrawBlendMode::ADDITIVE);
        batchImage->bind();
        g->drawVAO(&quads);
        batchImage->unbind();
        if(batchAdditive) g->setBlendMode(DrawBlendMode::ALPHA);
        quads.clear();
    };
    g->setColor(Colors::WHITE);

    for(auto layer = (uSz)first; layer <= (uSz)last; layer++) {
        if(((Layer)layer == Layer::FAIL && sb.passing) || ((Layer)layer == Layer::PASS && !sb.passing)) continue;

        for(const u32 index : sb.live[layer]) {
            const auto state = sb.stateAt(index, sb.time, true);
            if(!state || state->scale.x == 0.f || state->scale.y == 0.f) continue;
            const Sprite &sprite = sb.sprites[index];
            const auto [image, imageScale] = sb.frames[sprite.firstImage + state->frame];
            if(!image || !image->isReady()) continue;

            if(image != batchImage || state->additive != batchAdditive) {
                flush();
                batchImage = image;
                batchAdditive = state->additive;
            }

            // a sprite is mirrored in place: where it is stays the same, flipped or with a negative scale
            const vec2 size{(f32)image->getWidth(), (f32)image->getHeight()};
            const vec2 originFromCenter = (sprite.origin - 0.5f) * size;
            const vec2 mirror{state->flipH != (state->scale.x < 0.f) ? -1.f : 1.f,
                              state->flipV != (state->scale.y < 0.f) ? -1.f : 1.f};
            // the image edges, as offsets from its position before scaling and rotation
            const vec2 low = -size / 2.f * mirror - originFromCenter;
            const vec2 high = size / 2.f * mirror - originFromCenter;

            // the image axes on the screen, scaled and rotated
            const f32 cosine = std::cos(state->rotation), sine = std::sin(state->rotation);
            const vec2 imageX = (axisX * cosine + axisY * sine) * std::abs(state->scale.x) * imageScale;
            const vec2 imageY = (axisY * cosine - axisX * sine) * std::abs(state->scale.y) * imageScale;
            const vec2 pos = onScreen(state->pos);
            const auto corner = [&](f32 x, f32 y) {
                const vec2 p = pos + imageX * x + imageY * y;
                return vec3{p.x, p.y, 0.f};
            };
            quads.addVertices(
                std::array{corner(low.x, low.y), corner(high.x, low.y), corner(high.x, high.y), corner(low.x, high.y)});
            quads.addTexcoords(std::array{vec2{0.f, 0.f}, vec2{1.f, 0.f}, vec2{1.f, 1.f}, vec2{0.f, 1.f}});

            const vec3 colour = state->colour * view.brightness;
            const Color color = argb(state->alpha * view.alpha, colour.x, colour.y, colour.z);
            quads.addColors(std::array{color, color, color, color});
        }
    }
    flush();

    if(!sb.widescreen) g->popClipRect();
}

StoryboardLoader::StoryboardLoader() = default;
StoryboardLoader::~StoryboardLoader() = default;

void StoryboardLoader::start(const DatabaseBeatmap &map, std::shared_ptr<const std::vector<u8>> osuFile,
                             Storyboard::Load what, Lane lane) {
    const Skin *skin = osu->getSkin();
    this->loading.reset();
    this->what = what;
    this->reading = Async::submit_cancellable(
        [folder = std::string{map.getFolder()}, osuPath = std::string{map.getFilePath()}, osuFile = std::move(osuFile),
         skinDirs = skin ? skin->search_dirs
                         : std::vector<std::string>{}](const Sync::stop_token &tok) -> Mc::unique_ptr<Storyboard> {
            std::string osuRead;
            if(!osuFile) {
                File file(osuPath);
                if(!file.canRead()) return nullptr;
                osuRead = file.readToString();
            }
            const BeatmapFile osu = osuFile ? BeatmapFile{Mc::span<const u8>{*osuFile}} : BeatmapFile{osuRead};

            std::string osb;
            if(const std::string osbFile = Storyboard::findOsbFile(folder, osu); !osbFile.empty()) {
                File file(folder + osbFile);
                if(file.canRead()) osb = file.readToString();
            }
            if(tok.stop_requested()) return nullptr;

            std::string background;
            BeatmapFile::Event event;
            for(const auto line : osu.getEntries(BeatmapFile::SectionKind::EVENTS)) {
                if(BeatmapFile::parse(line.text, event) && event.kind == BeatmapFile::Event::Kind::BACKGROUND) {
                    background = event.file;
                    if(!background.empty()) break;
                }
            }

            auto storyboard = Mc::make_unique<Storyboard>(folder, osu.getBytes(), osb, std::move(background), skinDirs);
            if(storyboard->isEmpty()) return nullptr;
            return storyboard;
        },
        lane);
}

void StoryboardLoader::cancel() {
    this->reading = {};
    this->loading.reset();
}

bool StoryboardLoader::isLoading() const { return this->reading.valid() || this->loading; }

std::optional<Mc::unique_ptr<Storyboard>> StoryboardLoader::finish() {
    if(this->reading.valid()) {
        if(!this->reading.is_ready()) return std::nullopt;
        this->loading = this->reading.get();
        if(!this->loading) return Mc::unique_ptr<Storyboard>{};
        this->loading->load(this->what);
    }
    if(!this->loading || !this->loading->isReady()) return std::nullopt;
    return std::move(this->loading);
}

// NOLINTEND(cppcoreguidelines-init-variables)
