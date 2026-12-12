#pragma once
// Copyright (c) 2020, PG, All rights reserved.
#include <span>
#include <string>

#define VPROF_MAIN()                 \
    g_profCurrentProfile.mainprof(); \
    VPROF("Main")

#define VPROF(name) VPROF_(name, VPROF_BUDGETGROUP_ROOT)
#define VPROF_(name, group) ProfilerScope Prof_(name, group);

#define VPROF_BUDGET(name, group) VPROF_(name, group)

#define VPROF_SCOPE_BEGIN(name) \
    do {                        \
    VPROF(name)
#define VPROF_SCOPE_END() \
    }                     \
    while(0)

#define VPROF_ENTER_SCOPE(name, group) g_profCurrentProfile.enterScope(name, group)
#define VPROF_EXIT_SCOPE() g_profCurrentProfile.exitScope()
#define VPROF_SCOPE_BARRIER() ProfilerScopeBarrier ProfBarrier_;

#define VPROF_BUDGETGROUP_ROOT "Root"
#define VPROF_BUDGETGROUP_SLEEP "Sleep"
#define VPROF_BUDGETGROUP_EVENTS "Events"
#define VPROF_BUDGETGROUP_BETWEENFRAMES "BetweenFrames"
#define VPROF_BUDGETGROUP_UPDATE "Update"
#define VPROF_BUDGETGROUP_DRAW "Draw"
#define VPROF_BUDGETGROUP_DRAW_SWAPBUFFERS "SwapBuffers"

// #define DETAILED_PROFILING

#ifdef DETAILED_PROFILING
#include <numeric>

#include "ContainerRanges.h"

#include "fmt/ranges.h"
#include "Timing.h"

#define DBGTIME(amt__, ...)                                                  \
    do {                                                                     \
        static_assert((uint32_t)amt__ > 0 && (uint32_t)amt__ <= 4096);       \
        static thread_local std::array<double, (uint32_t)amt__> lasttms__{}; \
        static thread_local uint32_t lti__ = 0;                              \
        static thread_local double overall_max__ = 0.0;                      \
        const double before__ = Timing::getTimeReal();                       \
        do {                                                                 \
            __VA_ARGS__;                                                     \
        } while(false);                                                      \
        const double after__ = Timing::getTimeReal();                        \
        lasttms__[lti__ % (uint32_t)amt__] = after__ - before__;             \
        if(!(++lti__ % (uint32_t)amt__)) {                                   \
            lti__ = 0;                                                       \
            auto current_max__ = *Mc::ranges::max_element(lasttms__);        \
            if(current_max__ > overall_max__) overall_max__ = current_max__; \
            logRaw("\n\tTIME FOR: " #__VA_ARGS__);                           \
            logRaw("\tmax overall: {:.8f}" \
                 "\n\taverage: {:.4f} min: {:.4f} max: {:.4f}" \
                 "\n\tpast " MC_STRINGIZE(__amt__) " times:" \
                                                   "\n\t[ {:.4f} ]", \
                            overall_max__, std::reduce(lasttms__.begin(), lasttms__.end(), 0.0) / ((uint32_t)amt__),  \
                            *Mc::ranges::min_element(lasttms__), current_max__, fmt::join(lasttms__, ", "));                                 \
        }                                                                    \
    } while(false);

#define VPROF_MAX_NUM_BUDGETGROUPS 128
#define VPROF_MAX_NUM_NODES 128
#define VPROF_BUDGET_DBG VPROF_BUDGET
#else
#define DBGTIME(...) __VA_ARGS__;
#define VPROF_MAX_NUM_BUDGETGROUPS 32
#define VPROF_MAX_NUM_NODES 32
#define VPROF_BUDGET_DBG(...)
#endif

namespace Profiling {
void vprofToggleCB(float oldValue, float newValue);
}

class ProfilerNode {
    friend class ProfilerProfile;

   public:
    ProfilerNode();
    ProfilerNode(const char *name, const char *group, ProfilerNode *parent);

    void enterScope();
    bool exitScope();

    [[nodiscard]] inline const char *getName() const { return this->name.c_str(); }
    [[nodiscard]] inline int getGroupID() const { return this->iGroupID; }

    [[nodiscard]] inline ProfilerNode *getParent() const { return this->parent; }
    [[nodiscard]] inline ProfilerNode *getChild() const { return this->child; }
    [[nodiscard]] inline ProfilerNode *getSibling() const { return this->sibling; }

    [[nodiscard]] inline double getTimeCurrentFrame() const {
        return this->fTimeCurrentFrame;
    }  // NOTE: this is incomplete if retrieved within engine update(), use getTimeLastFrame() instead
    [[nodiscard]] inline double getTimeLastFrame() const { return this->fTimeLastFrame; }

   private:
    void constructor(const char *name, const char *group, ProfilerNode *parent);

    ProfilerNode *getSubNode(const char *name, const char *group);

    // scope names are string literals, so the address where the node name was last seen is checked first. the same name
    // at another address (another copy of the literal, or code that was reloaded) still matches and moves the address
    inline bool isNamed(const char *name) {
        if(name == this->nameAddress) return true;  // NOTE: pointer comparison
        if(this->name != name) return false;
        this->nameAddress = name;
        return true;
    }

    std::string name;
    const char *nameAddress;
    int iGroupID;

    ProfilerNode *parent;
    ProfilerNode *child;
    ProfilerNode *sibling;

    int iNumRecursions;
    double fTime;
    double fTimeCurrentFrame;
    double fTimeLastFrame;
};

class ProfilerProfile {
    friend class ProfilerNode;

   public:
    ProfilerProfile(bool manualStartViaMain = false);

    inline void mainprof() {
        if(this->bEnableScheduled) {
            this->bEnableScheduled = false;
            this->root.enterScope();
        }

        // collect all durations from the last frame and store them as a complete set
        if(this->iEnabled > 0) {
            for(int i = 0; i < this->iNumNodes; i++) {
                this->nodes[i].fTimeLastFrame = this->nodes[i].fTimeCurrentFrame;
                if(this->nodes[i].iNumRecursions == 0) this->nodes[i].fTimeCurrentFrame = 0.0;
            }
            this->logSlowFrame();
        }
    }

    inline void start() {
        if(++this->iEnabled == 1) {
            if(this->bManualStartViaMain)
                this->bEnableScheduled = true;
            else
                this->root.enterScope();
        }
    }

    inline void stop() {
        if(--this->iEnabled == 0) {
            if(!this->bEnableScheduled) this->root.exitScope();

            this->bEnableScheduled = false;
        }
    }

    inline void enterScope(const char *name, const char *group) {
        // an enclosing scope isn't being tracked, so just keep the depth up to date (nothing else may be touched here,
        // otherwise the matching exitScope() calls would desync the tree)
        if(this->iUntrackedScopes > 0) {
            this->iUntrackedScopes++;
            return;
        }

        if((this->iEnabled != 0 && !this->bEnableScheduled) || !this->bAtRoot) {
            if(!this->curNode->isNamed(name)) {
                ProfilerNode *subNode = this->curNode->getSubNode(name, group);
                if(subNode == nullptr) {  // out of nodes, don't track this scope (nor anything below it)
                    this->iUntrackedScopes = 1;
                    return;
                }

                this->curNode = subNode;
            }

            this->curNode->enterScope();

            this->bAtRoot = (this->curNode == &this->root);
        }
    }

    inline void exitScope() {
        if(this->iUntrackedScopes > 0) {
            this->iUntrackedScopes--;
            return;
        }

        if(!this->bAtRoot || (this->iEnabled != 0 && !this->bEnableScheduled)) {
            if(!this->bAtRoot && this->curNode->exitScope()) this->curNode = this->curNode->parent;

            this->bAtRoot = (this->curNode == &this->root);
        }
    }

    // stops the profiler from tracking anything until the returned depth is handed back to endUntrackedScope()
    // (see ProfilerScopeBarrier)
    [[nodiscard]] inline int beginUntrackedScope() {
        const int prevUntrackedScopes = this->iUntrackedScopes;
        this->iUntrackedScopes = 1;
        return prevUntrackedScopes;
    }

    inline void endUntrackedScope(int prevUntrackedScopes) { this->iUntrackedScopes = prevUntrackedScopes; }

    [[nodiscard]] inline bool isEnabled() const { return (this->iEnabled != 0 || this->bEnableScheduled); }
    [[nodiscard]] inline bool isAtRoot() const { return this->bAtRoot; }

    [[nodiscard]] inline int getNumGroups() const { return this->iNumGroups; }
    [[nodiscard]] inline int getNumNodes() const { return this->iNumNodes; }

    [[nodiscard]] inline const ProfilerNode *getRoot() const { return &this->root; }

    [[nodiscard]] inline const char *getGroupName(int groupID) const {
        return this->groups[groupID < 0 ? 0 : (groupID > this->iNumGroups - 1 ? this->iNumGroups - 1 : groupID)]
            .name.c_str();
    }

    [[nodiscard]] inline double sumTimes(int groupID) const { return this->sumTimes(&this->root, groupID); };
    [[nodiscard]] double sumTimes(const ProfilerNode *node, int groupID) const;

    // the last frame split by group: out[groupID] is the time spent in scopes of that group, without the scopes of other
    // groups nested in them, so the groups add up to the whole frame (time no scope covers goes to the root group).
    // groups from out.size() on are left out
    void getGroupTimes(std::span<double> out) const;

    // forgets the addresses where node names were last seen (see ProfilerNode::isNamed()). call it before unloading
    // code whose string literals named scopes: a different literal could show up at the same address later
    void forgetNameAddresses();

   private:
    struct BUDGETGROUP {
        std::string name;
    };

    int groupNameToID(const char *group);
    void logSlowFrame() const;

    int iNumGroups;
    BUDGETGROUP groups[VPROF_MAX_NUM_BUDGETGROUPS]{};

    bool bManualStartViaMain;

    int iEnabled;
    bool bEnableScheduled;
    bool bAtRoot;
    int iUntrackedScopes;  // how deep we currently are inside a scope which is not part of the tree
    ProfilerNode root;
    ProfilerNode *curNode;

    int iNumNodes;
    ProfilerNode nodes[VPROF_MAX_NUM_NODES];
};

extern ProfilerProfile g_profCurrentProfile;

struct ProfilerScope {
    inline ProfilerScope(const char *name, const char *group) { g_profCurrentProfile.enterScope(name, group); }
    inline ~ProfilerScope() { g_profCurrentProfile.exitScope(); }
};

// blocks the profiler from tracking anything entered below it, and restores the previous state when it goes out of scope.
struct ProfilerScopeBarrier {
    inline ProfilerScopeBarrier() : iPrevUntrackedScopes(g_profCurrentProfile.beginUntrackedScope()) {}
    inline ~ProfilerScopeBarrier() { g_profCurrentProfile.endUntrackedScope(this->iPrevUntrackedScopes); }

   private:
    int iPrevUntrackedScopes;
};
