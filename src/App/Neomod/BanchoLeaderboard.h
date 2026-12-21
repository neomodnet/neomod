#pragma once
// Copyright (c) 2023, kiwec, All rights reserved.

#include "types.h"

class DatabaseBeatmap;

namespace BANCHO::Leaderboard {
void fetch_online_scores(const DatabaseBeatmap *beatmap);
}  // namespace BANCHO::Leaderboard
