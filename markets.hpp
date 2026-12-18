#pragma once
#include <cmath>
#include <cstddef>

namespace fm {
struct Point { float x, y, z; };
struct Market { const char* name; Point position; };

// Selected grocery, market, seafood and tackle POIs from VISE v0.8.0
// plugins/vise-menu/src/world_poi_catalog.hpp (MIT, third_party/vise/LICENSE).
// These are buildings / map pins. The radius allows for doorways and counters.
inline constexpr Market markets[] = {
    {"247 - Bayside", {-419.9f, 1620.9f, 4.7f}},
    {"247 - Belville", {-1798.2f, 2701.9f, 19.4f}},
    {"247 - Downtown", {-896.9f, 105.8f, 12.8f}},
    {"247 - Key Lento", {-2000.4f, -5352.8f, 8.9f}},
    {"247 - Millport", {-1426.3f, 6359.4f, 98.9f}},
    {"247 - Ocean Beach", {1801.1f, 310.7f, 4.6f}},
    {"247 - Waning Sands", {-305.4f, 4236.7f, 6.2f}},
    {"247 - Washington Beach", {936.6f, 2906.2f, 6.6f}},
    {"247 - West Vice-Dale County", {-4486.6f, 223.7f, 11.4f}},
    {"Alpha Convenience Store - Gellhorn", {-5281.9f, 3577.0f, 64.9f}},
    {"Blessed Food Market", {-1100.3f, 1203.6f, 6.2f}},
    {"Chuck's Tackle & Shot", {-2143.3f, -5533.0f, 5.9f}},
    {"Hugo's Quick-Mart", {-888.7f, 888.2f, 4.1f}},
    {"Leonida Key Lento Mini Mart", {-2804.8f, -6301.0f, 5.1f}},
    {"LTD Food Mart - Ocean Beach", {1800.4f, 43.3f, 4.2f}},
    {"Quick Picks Mini Mart", {-793.9f, -278.0f, 3.9f}},
    {"Redshaw's General Store", {-3151.6f, 6971.6f, 139.1f}},
    {"Rico's Convenience Store", {-1283.0f, 803.1f, 6.5f}},
    {"Trotman's Supermarket", {-1124.6f, 6470.7f, 31.7f}},
    {"Vetiver Minimarket", {-1007.7f, 1540.9f, 5.4f}},
    {"Xero Food Mart - Belville", {-1423.5f, 2523.3f, 16.3f}},
    {"Xero Food Mart - Buckskin Swamp", {-3634.5f, 750.9f, 2.9f}},
    {"Xero Food Mart - Buckskin Swamp", {-3560.0f, 834.5f, 7.1f}},
    {"Xero Food Mart - Crosstown", {-700.7f, 1156.1f, 2.4f}},
    {"Xero Food Mart - Grassrivers", {-6228.1f, -778.8f, 7.7f}},
    {"Xero Food Mart - Grassrivers", {-4098.2f, -2360.0f, 27.4f}},
    {"Xero Food Mart - La Perle", {-622.1f, 1918.2f, 3.9f}},
    {"Xero Food Mart - Rockridge", {-1289.3f, 996.1f, 4.5f}},
    {"Xero Food Mart - Salton", {-1571.9f, -88.5f, 3.3f}},
    {"Xero Food Mart - South Kelly County", {-5332.2f, 1097.7f, 57.5f}},
    {"Xero Food Mart - Southside", {-1674.1f, -2186.9f, 5.1f}},
    {"Xero Food Mart - Southwind", {-6378.6f, -6396.6f, 3.7f}},
    {"Xero Food Mart - Tequesta", {-1108.6f, -888.3f, 2.7f}},
    {"Xero Food Mart - Waning Sands", {159.2f, 4040.7f, 3.6f}},
    {"XYZ Market", {-780.9f, 986.6f, 3.9f}},
    {"247 - Hamlet", {-2223.0f, -3187.8f, 10.9f}},
    {"247 - Port Gellhorn", {-6361.9f, 3532.1f, 7.7f}},
    {"Alpha Convenience Store - Belville", {-797.6f, 2942.1f, 7.6f}},
    {"Buck Creek Country Store", {-6864.8f, 544.1f, 2.0f}},
    {"Cane Grocery", {-2800.1f, 4369.8f, 23.2f}},
    {"Chumbox Seafood", {-2275.4f, -3469.2f, 8.4f}},
    {"Elena's Fruit Market", {-2883.3f, 758.7f, 3.7f}},
    {"Flea Market Fruit Stalls", {-2799.2f, 689.6f, 3.8f}},
    {"Jim's Mini Mart", {-5145.0f, -3186.4f, 4.3f}},
    {"LTD Food Mart - Capri", {-6843.4f, 537.4f, 0.0f}},
    {"LTD Food Mart - Hamlet", {-2588.6f, -3051.0f, 11.3f}},
    {"Poppers Convenience Store", {-4931.3f, -3426.8f, 1.2f}},
    {"Produce Stall", {-5823.2f, 5279.1f, 68.5f}},
    {"Produce Stall", {-5728.6f, 4241.7f, 26.3f}},
    {"Produce Stall", {-307.4f, 45.1f, 3.4f}},
    {"Ramon's Groceries", {-2588.5f, -3287.9f, 0.0f}},
    {"Vortex & Percy's General Store", {-3267.1f, 4253.5f, 31.1f}},
    {"Xero Food Mart - Ambrosia", {-2659.5f, 4158.6f, 24.3f}},
    {"Xero Food Mart - Capri", {-6536.3f, -183.8f, 8.4f}},
    {"247 - Emerald Springs", {-3371.4f, 2815.5f, 12.8f}},
    {"LTD Food Mart - Ocean Beach", {1611.4f, 122.6f, 3.7f}},
    {"247 - West Kalaga", {-4038.9f, 7182.9f, 65.6f}},
    {"Convenience Store", {-6324.2f, 3284.6f, 5.7f}},
    {"Convenience Store", {-2675.1f, -6113.7f, 4.9f}},
    {"Convenience Store", {-676.8f, 1231.5f, 2.9f}},
    {"Gas & General Store", {-2939.1f, -4127.2f, 2.7f}},
    {"Prince Minimarket", {-1001.4f, 1358.9f, 5.3f}},
    {"Ruth & Tamar's Market", {-845.5f, 1730.8f, 6.9f}},
    {"Tisha-Wocka Market", {-2786.8f, 737.8f, 13.8f}},
};

inline bool withinRange(Point a, Point b, float radius, float height) {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx*dx + dy*dy <= radius*radius && std::abs(a.z - b.z) <= height;
}

inline const Market* marketAt(Point player) {
    for (const auto& market : markets)
        if (withinRange(player, market.position, 14.f, 5.f)) return &market;
    return nullptr;
}
} // namespace fm
