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

    // High end of a path on this tile (top of a sloped bank, otherwise the path height).
    inline int32_t PathHighZ(const TileInfo& t)
    {
        return t.groundSlope == SlopeKind::sloped ? t.groundZ + kPlanPathHeightStep : t.groundZ;
    }

    inline int32_t PathLowZ(const TileInfo& t)
    {
        return t.groundZ;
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
        if (tile.slope == SlopeKind::sloped && tile.z + kPlanPathHeightStep > kPlanFootpathMaxHeight)
            return "too_high";
        if (waterZ > tile.z)
            return "underwater";
        return nullptr;
    }

    // Fill a span with a monotonic even grade from entryZ to landingZ. No mid-span dip.
    inline bool AppendBridge(
        std::vector<PlannedTile>& out, const std::vector<TileInfo>& infos, int32_t gapBegin, int32_t gapEnd, int32_t entryZ,
        int32_t landingZ, bool hasLanding, int32_t group)
    {
        const int32_t n = gapEnd - gapBegin;
        if (n <= 0)
            return false;

        const int32_t floorZ = std::min(entryZ, landingZ);
        int32_t startZ = entryZ;
        int32_t endZ = landingZ;
        int32_t waterMax = 0;
        for (int32_t i = gapBegin; i < gapEnd; i++)
            waterMax = std::max(waterMax, infos[i].waterZ);
        if (waterMax > floorZ)
        {
            const int32_t lift = SnapUp(floorZ, waterMax) - floorZ;
            startZ += lift;
            endZ += lift;
        }

        if (std::min(startZ, endZ) < kPlanFootpathMinHeight || std::max(startZ, endZ) > kPlanFootpathMaxHeight)
            return false;

        const int32_t riseSteps = (endZ - startZ) / kPlanPathHeightStep;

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

            // Bias so a small rise is centred in the span, not piled at the end.
            const int32_t zStart = startZ + ((k * riseSteps + n / 2) / n) * kPlanPathHeightStep;
            const int32_t zEnd = startZ + (((k + 1) * riseSteps + n / 2) / n) * kPlanPathHeightStep;

            PlannedTile pt{};
            pt.x = info.x;
            pt.y = info.y;
            pt.group = group;
            if (zEnd > zStart)
            {
                pt.z = zStart;
                pt.slope = SlopeKind::sloped;
                pt.slopeDir = dir;
            }
            else if (zEnd < zStart)
            {
                pt.z = zEnd;
                pt.slope = SlopeKind::sloped;
                pt.slopeDir = DirectionReverse(dir);
            }
            else
            {
                pt.z = zStart;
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
        // Begin/end heights are the top of the path on the first and last tiles
        // (the high end of a sloped bank, not the bottom of the slope into a canyon).
        const int32_t h0 = PathHighZ(infos.front());
        const int32_t h1 = PathHighZ(infos.back());
        const int32_t floorZ = std::min(h0, h1);

        int32_t group = 0;
        int32_t i = 0;
        while (i < n)
        {
            const bool belowFloor = infos[i].valid && PathLowZ(infos[i]) < floorZ;
            const bool needsGap = !infos[i].valid || infos[i].hasWater || belowFloor;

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

            int32_t j = i;
            while (j < n && (!infos[j].valid || infos[j].hasWater || PathLowZ(infos[j]) < floorZ))
                j++;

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

            const bool haveEntry = !out.empty();
            int32_t entryZ = h0;
            if (haveEntry)
            {
                const uint8_t toward = DirectionBetween(out.back().x, out.back().y, infos[i].x, infos[i].y);
                entryZ = ExitZ(out.back(), toward);
            }
            entryZ = std::max(entryZ, floorZ);

            const bool hasLanding = j < n && infos[j].valid && !infos[j].hasWater && PathLowZ(infos[j]) >= floorZ;
            int32_t landingZ = hasLanding ? infos[j].groundZ : h1;
            landingZ = std::max(landingZ, floorZ);

            group++;
            AppendBridge(out, infos, i, j, entryZ, landingZ, hasLanding, group);
            i = j;
        }

        return out;
    }

    // Largest uniform Z offset (in raw units) that keeps every tile legal.
    inline int32_t ClampDeltaZ(const std::vector<PlannedTile>& plan, const std::vector<TileInfo>& infos, int32_t deltaZ)
    {
        if (plan.empty() || deltaZ == 0)
            return 0;

        int32_t allowedMin = -kPlanFootpathMaxHeight;
        int32_t allowedMax = kPlanFootpathMaxHeight;
        for (const auto& p : plan)
        {
            int32_t waterZ = 0;
            for (const auto& info : infos)
            {
                if (info.x == p.x && info.y == p.y)
                {
                    waterZ = info.waterZ;
                    break;
                }
            }
            const int32_t top = p.slope == SlopeKind::sloped ? p.z + kPlanPathHeightStep : p.z;
            allowedMin = std::max(allowedMin, kPlanFootpathMinHeight - p.z);
            if (waterZ > 0)
                allowedMin = std::max(allowedMin, waterZ - p.z);
            allowedMax = std::min(allowedMax, kPlanFootpathMaxHeight - top);
        }
        if (allowedMin > allowedMax)
            return 0;
        return std::clamp(deltaZ, allowedMin, allowedMax);
    }

    inline void ApplyDeltaZ(std::vector<PlannedTile>& plan, int32_t deltaZ)
    {
        if (deltaZ == 0)
            return;
        for (auto& p : plan)
            p.z += deltaZ;
    }
} // namespace OpenRCT2::TouchPath
