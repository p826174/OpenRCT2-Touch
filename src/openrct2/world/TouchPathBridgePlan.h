/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace OpenRCT2::TouchPath
{
    // Must match Footpath.h / Location.hpp / TileElementBase.h.
    constexpr int32_t kPlanPathHeightStep = 16;
    constexpr int32_t kPlanFootpathMinHeight = 16;
    constexpr int32_t kPlanFootpathMaxHeight = 248 * 8;
    constexpr uint8_t kDirWest = 0;
    constexpr uint8_t kDirNorth = 1;
    constexpr uint8_t kDirEast = 2;
    constexpr uint8_t kDirSouth = 3;

    enum class SlopeKind : uint8_t
    {
        flat = 0,
        sloped = 1,
    };

    struct TileInfo
    {
        int32_t x{};
        int32_t y{};
        int32_t groundZ{};
        int32_t landZ{};
        int32_t waterZ{};
        SlopeKind groundSlope{ SlopeKind::flat };
        uint8_t groundSlopeDir{};
        bool valid{};
        // True when this tile has standing water (water surface above the raw land).
        // Do not use (waterZ > groundZ): a raised/sloped bank can lift groundZ up to
        // the water line, which is what split r16 bridges into disconnected planks.
        bool hasWater{};
    };

    struct PlannedTile
    {
        int32_t x{};
        int32_t y{};
        int32_t z{};
        SlopeKind slope{ SlopeKind::flat };
        uint8_t slopeDir{};
        int32_t group{};
    };

    inline uint8_t DirectionBetween(int32_t ax, int32_t ay, int32_t bx, int32_t by)
    {
        if (bx > ax)
            return kDirEast;
        if (bx < ax)
            return kDirWest;
        if (by > ay)
            return kDirNorth;
        return kDirSouth;
    }

    inline uint8_t DirectionReverse(uint8_t dir)
    {
        return static_cast<uint8_t>((dir + 2) & 3);
    }

    inline int32_t ExitZ(const PlannedTile& tile, uint8_t toward)
    {
        if (tile.slope == SlopeKind::sloped && tile.slopeDir == toward)
            return tile.z + kPlanPathHeightStep;
        return tile.z;
    }

    inline int32_t SnapUp(int32_t from, int32_t minZ)
    {
        if (minZ <= from)
            return from;
        const int32_t steps = (minZ - from + kPlanPathHeightStep - 1) / kPlanPathHeightStep;
        return from + steps * kPlanPathHeightStep;
    }

    // Simulated placement used by the isolated test (matches FootpathPlaceAction limits
    // for water and height). Returns nullptr on success, or a short error name.
    inline const char* SimulatePlace(const PlannedTile& tile, int32_t waterZ)
    {
        if (tile.z < kPlanFootpathMinHeight)
            return "too_low";
        if (tile.z > kPlanFootpathMaxHeight)
            return "too_high";
        if (waterZ > tile.z)
            return "underwater";
        return nullptr;
    }

    inline bool AppendBridge(
        std::vector<PlannedTile>& out, const std::vector<TileInfo>& infos, int32_t gapBegin, int32_t gapEnd, int32_t entryZ,
        int32_t landingZ, bool hasLanding, int32_t group)
    {
        const int32_t n = gapEnd - gapBegin;
        if (n <= 0)
            return false;

        int32_t deckZ = entryZ;
        if (hasLanding)
            deckZ = SnapUp(deckZ, landingZ);
        for (int32_t i = gapBegin; i < gapEnd; i++)
        {
            if (infos[i].waterZ > deckZ)
                deckZ = SnapUp(deckZ, infos[i].waterZ);
        }

        if (deckZ < kPlanFootpathMinHeight || deckZ > kPlanFootpathMaxHeight)
            return false;

        const int32_t riseIn = std::max(0, (deckZ - entryZ) / kPlanPathHeightStep);
        const int32_t dropOut = hasLanding ? std::max(0, (deckZ - landingZ) / kPlanPathHeightStep) : 0;
        if (riseIn + dropOut > n)
            return false;

        std::vector<PlannedTile> span;
        span.reserve(static_cast<size_t>(n));
        for (int32_t k = 0; k < n; k++)
        {
            const int32_t idx = gapBegin + k;
            const auto& info = infos[idx];
            uint8_t dir = kDirEast;
            if (k + 1 < n)
                dir = DirectionBetween(info.x, info.y, infos[idx + 1].x, infos[idx + 1].y);
            else if (hasLanding && gapEnd < static_cast<int32_t>(infos.size()))
                dir = DirectionBetween(info.x, info.y, infos[gapEnd].x, infos[gapEnd].y);
            else if (k > 0)
                dir = DirectionBetween(infos[idx - 1].x, infos[idx - 1].y, info.x, info.y);

            PlannedTile pt{};
            pt.x = info.x;
            pt.y = info.y;
            pt.group = group;
            if (k < riseIn)
            {
                pt.z = entryZ + k * kPlanPathHeightStep;
                pt.slope = SlopeKind::sloped;
                pt.slopeDir = dir;
            }
            else if (k >= n - dropOut)
            {
                const int32_t offset = k - (n - dropOut);
                pt.z = deckZ - (offset + 1) * kPlanPathHeightStep;
                pt.slope = SlopeKind::sloped;
                pt.slopeDir = DirectionReverse(dir);
            }
            else
            {
                pt.z = deckZ;
                pt.slope = SlopeKind::flat;
                pt.slopeDir = 0;
            }

            if (pt.z < kPlanFootpathMinHeight || pt.z > kPlanFootpathMaxHeight)
                return false;
            if (infos[idx].waterZ > pt.z)
                return false;

            span.push_back(pt);
        }

        out.insert(out.end(), span.begin(), span.end());
        return true;
    }

    inline std::vector<PlannedTile> PlanTiles(const std::vector<TileInfo>& infos)
    {
        std::vector<PlannedTile> out;
        if (infos.empty())
            return out;

        const int32_t n = static_cast<int32_t>(infos.size());
        int32_t group = 0;
        int32_t i = 0;
        while (i < n)
        {
            const bool haveEntry = !out.empty();
            int32_t entryZ = 0;
            if (haveEntry)
            {
                const uint8_t toward = DirectionBetween(out.back().x, out.back().y, infos[i].x, infos[i].y);
                entryZ = ExitZ(out.back(), toward);
            }

            const bool dropTooFar = haveEntry && infos[i].valid && !infos[i].hasWater
                && (entryZ - infos[i].groundZ) > kPlanPathHeightStep;
            const bool needsGap = !infos[i].valid || infos[i].hasWater || dropTooFar;

            if (!needsGap)
            {
                PlannedTile pt{};
                pt.x = infos[i].x;
                pt.y = infos[i].y;
                pt.z = infos[i].groundZ;
                pt.slope = infos[i].groundSlope;
                pt.slopeDir = infos[i].groundSlopeDir;
                pt.group = 0;
                out.push_back(pt);
                i++;
                continue;
            }

            const int32_t bankZ = haveEntry ? entryZ : 0;
            int32_t j = i;
            while (j < n)
            {
                if (!infos[j].valid || infos[j].hasWater)
                {
                    j++;
                    continue;
                }
                if (!haveEntry || infos[j].groundZ >= bankZ - kPlanPathHeightStep)
                    break;
                j++;
            }

            if (j <= i)
            {
                if (infos[i].valid)
                {
                    PlannedTile pt{};
                    pt.x = infos[i].x;
                    pt.y = infos[i].y;
                    pt.z = infos[i].groundZ;
                    pt.slope = infos[i].groundSlope;
                    pt.slopeDir = infos[i].groundSlopeDir;
                    pt.group = 0;
                    out.push_back(pt);
                }
                i++;
                continue;
            }

            const bool hasLanding = j < n && infos[j].valid && !infos[j].hasWater;
            if (!haveEntry && !hasLanding)
                break;

            const int32_t useEntryZ = haveEntry ? entryZ : infos[j].groundZ;
            const int32_t landingZ = hasLanding ? infos[j].groundZ : useEntryZ;
            group++;
            AppendBridge(out, infos, i, j, useEntryZ, landingZ, hasLanding, group);
            i = j;
        }

        return out;
    }
} // namespace OpenRCT2::TouchPath
