// Copyright (c) 2020, PG, All rights reserved.
#include "Profiler.h"

#include "Algorithms.h"
#include "BaseEnvironment.h"
#include "ContainerRanges.h"
#include "ConVar.h"
#include "Logging.h"
#include "Timing.h"

#include "fmt/format.h"

#include <iterator>
#include <utility>

ProfilerProfile g_profCurrentProfile(true);

// weird extra namespace here due to msvc linkage issues for callback in ConVarDefs.h
namespace Profiling {
void vprofToggleCB(float oldValue, float newValue) {
    const bool enable = newValue != 0.f;
    if(enable == (oldValue != 0.f)) return;

    if(enable)
        g_profCurrentProfile.start();
    else
        g_profCurrentProfile.stop();
}
}  // namespace Profiling

ProfilerProfile::ProfilerProfile(bool manualStartViaMain) : root("Root", VPROF_BUDGETGROUP_ROOT, nullptr) {
    this->bManualStartViaMain = manualStartViaMain;

    this->iEnabled = 0;
    this->bEnableScheduled = false;
    this->bAtRoot = true;
    this->iUntrackedScopes = 0;
    this->curNode = &this->root;

    this->iNumGroups = 0;
    for(auto &group : this->groups) {
        group.name.clear();
    }

    this->iNumNodes = 0;

    // create all groups in predefined order
    this->groupNameToID(
        VPROF_BUDGETGROUP_ROOT);  // NOTE: the root group must always be the first group to be created here
    if constexpr(Env::cfg(FEAT::MAINCB)) {
        this->groupNameToID(VPROF_BUDGETGROUP_BETWEENFRAMES);
    } else {
        // cannot (easily) be measured separately with main callbacks
        this->groupNameToID(VPROF_BUDGETGROUP_SLEEP);
        this->groupNameToID(VPROF_BUDGETGROUP_EVENTS);
    }
    this->groupNameToID(VPROF_BUDGETGROUP_UPDATE);

    this->groupNameToID(VPROF_BUDGETGROUP_DRAW);
    this->groupNameToID(VPROF_BUDGETGROUP_DRAW_SWAPBUFFERS);
}

void ProfilerProfile::forgetNameAddresses() {
    this->root.nameAddress = nullptr;
    for(int i = 0; i < this->iNumNodes; i++) {
        this->nodes[i].nameAddress = nullptr;
    }
}

double ProfilerProfile::sumTimes(const ProfilerNode *node, int groupID) const {
    if(node == nullptr) return 0.0;

    double sum = 0.0;

    const ProfilerNode *sibling = node;
    while(sibling != nullptr) {
        if(sibling->iGroupID == groupID) {
            if(sibling == &this->root)
                return (this->root.child != nullptr
                            ? this->root.child->fTimeLastFrame
                            : this->root.fTimeLastFrame);  // special case: early return for the root group (total
                                                           // duration of the entire frame)
            else
                return (sum + sibling->fTimeLastFrame);
        } else {
            if(sibling->child != nullptr) sum += this->sumTimes(sibling->child, groupID);
        }

        sibling = sibling->sibling;
    }

    return sum;
}

void ProfilerProfile::getGroupTimes(std::span<double> out) const {
    Mc::ranges::fill(out, 0.0);

    const auto addNodes = [&](this const auto &self, const ProfilerNode *node) -> void {
        for(; node != nullptr; node = node->sibling) {
            double exclusive = node->fTimeLastFrame;
            for(const ProfilerNode *child = node->child; child != nullptr; child = child->sibling) {
                exclusive -= child->fTimeLastFrame;
            }
            // a scope entered more than once per frame only keeps its last time, so children can't add up to more
            // than their parent unless the timer is off by a rounding error
            if(std::cmp_less(node->iGroupID, out.size())) out[node->iGroupID] += Mc::max(exclusive, 0.0);
            self(node->child);
        }
    };
    addNodes(this->root.child);
}

void ProfilerProfile::logSlowFrame() const {
    const double thresholdMS = cv::vprof_log_slow_frames.getDouble();
    const ProfilerNode *main = this->root.child;
    if(thresholdMS <= 0.0 || main == nullptr || main->fTimeLastFrame * 1000.0 < thresholdMS) return;

    std::string tree;
    const auto appendNodes = [&](this const auto &self, const ProfilerNode *node, int depth) -> void {
        if(node == nullptr) return;
        self(node->sibling, depth);
        if(node->fTimeLastFrame <= 0.0) return;
        fmt::format_to(std::back_inserter(tree), "\n{:{}}[{:s}] - {:s} = {:.3f} ms", "", depth * 2, node->getName(),
                       this->getGroupName(node->iGroupID), node->fTimeLastFrame * 1000.0);
        self(node->child, depth + 1);
    };
    appendNodes(main, 0);

    debugLog("slow frame ({:.3f} ms):{:s}", main->fTimeLastFrame * 1000.0, tree);
}

int ProfilerProfile::groupNameToID(const char *group) {
    for(int i = 0; i < this->iNumGroups; i++) {
        if(this->groups[i].name == group) return i;
    }

    // NOTE: this can run during static init (from ProfilerNode's constructor), so no logging/engine access here
    if(this->iNumGroups >= VPROF_MAX_NUM_BUDGETGROUPS) return 0;  // out of groups, lump it in with the root group

    const int newID = this->iNumGroups;
    this->groups[this->iNumGroups++].name = group;
    return newID;
}

ProfilerNode::ProfilerNode() : ProfilerNode(nullptr, nullptr, nullptr) {}

ProfilerNode::ProfilerNode(const char *name, const char *group, ProfilerNode *parent) {
    this->constructor(name, group, parent);
}

void ProfilerNode::constructor(const char *name, const char *group, ProfilerNode *parent) {
    this->name = name != nullptr ? name : "";
    this->nameAddress = name;
    this->parent = parent;
    this->child = nullptr;
    this->sibling = nullptr;

    this->iNumRecursions = 0;
    this->fTime = 0.0;
    this->fTimeCurrentFrame = 0.0;
    this->fTimeLastFrame = 0.0;

    // NOTE: unused nodes in the pool are default constructed with no name/group, don't register those
    this->iGroupID = (group != nullptr ? g_profCurrentProfile.groupNameToID(group) : 0);
}

void ProfilerNode::enterScope() {
    if(this->iNumRecursions++ == 0) {
        this->fTime = Timing::getTimeReal();
    }
}

bool ProfilerNode::exitScope() {
    if(--this->iNumRecursions == 0) {
        this->fTime = Timing::getTimeReal() - this->fTime;
        this->fTimeCurrentFrame = this->fTime;
    }

    return (this->iNumRecursions == 0);
}

ProfilerNode *ProfilerNode::getSubNode(const char *name, const char *group) {
    // find existing node
    ProfilerNode *child = this->child;
    while(child != nullptr) {
        if(child->isNamed(name)) return child;

        child = child->sibling;
    }

    // "add" new node
    if(g_profCurrentProfile.iNumNodes >= VPROF_MAX_NUM_NODES) {
        static bool warned = false;
        if(!warned) {
            warned = true;
            debugLog("out of profiler nodes (increase VPROF_MAX_NUM_NODES), \"{}\" will not be tracked", name);
        }
        return nullptr;  // caller (ProfilerProfile::enterScope()) stops tracking until this scope is exited again
    }

    ProfilerNode *node = &(g_profCurrentProfile.nodes[g_profCurrentProfile.iNumNodes++]);
    node->constructor(name, group, this);
    node->sibling = this->child;
    this->child = node;

    return node;
}
