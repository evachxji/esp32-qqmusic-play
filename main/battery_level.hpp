#pragma once

// Piecewise Li-ion voltage-to-state-of-charge estimate (3.0x divider compensated).
constexpr int battery_percent_from_mv(int mv)
{
    struct Point { int mv; int percent; };
    constexpr Point points[] = {
        {3300, 0}, {3500, 10}, {3640, 20}, {3760, 40},
        {3880, 60}, {4000, 80}, {4150, 95}, {4200, 100},
    };
    if (mv <= points[0].mv) return points[0].percent;
    for (unsigned i = 1; i < sizeof(points) / sizeof(points[0]); ++i) {
        if (mv <= points[i].mv) {
            const int span_mv = points[i].mv - points[i - 1].mv;
            const int span_pct = points[i].percent - points[i - 1].percent;
            return points[i - 1].percent + (mv - points[i - 1].mv) * span_pct / span_mv;
        }
    }
    return 100;
}

// Shared battery percent reader implemented in main.cpp (reuses calibrated ADC/filter).
int qq_battery_percent();
bool qq_battery_charging();
