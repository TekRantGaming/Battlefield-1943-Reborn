// Present Run's sites on Iwo Jima (written by tools/xmas_presents/layout.py: do not edit by hand). Each is dry,
// level ground 30 m or more from every flag, clear of the level's objects, trees and rocks; kMiddle marks the
// golden present's (70 m from every flag, between them).
constexpr int kSiteCount = 57;
constexpr float kSites[kSiteCount][3] = {
    {12, 7.6, -280}, {-224, 13.1, -276}, {-236, 14.1, -256}, {-300, 7.5, -244}, {-216, 13.2, -244}, {-240, 15.1, -232},
    {-200, 13.8, -228}, {-220, 17.0, -212}, {-176, 15.7, -200}, {-200, 11.7, -184}, {-96, 16.5, -176}, {-140, 19.4, -168},
    {-172, 21.0, -164}, {-80, 16.2, -160}, {-64, 15.4, -140}, {-132, 21.0, -132}, {-164, 26.8, -124}, {-92, 21.0, -124},
    {-28, 10.9, -120}, {-144, 25.9, -112}, {-112, 21.0, -112}, {-76, 20.8, -100}, {0, 12.4, -100}, {-48, 21.7, -92},
    {32, 12.9, -92}, {-76, 20.8, -76}, {-52, 20.8, -68}, {28, 18.3, -68}, {4, 19.2, -64}, {-24, 20.8, -52},
    {-76, 24.8, -48}, {-112, 23.6, -44}, {-152, 7.5, -40}, {56, 11.7, -40}, {-140, 9.8, -20}, {-20, 20.7, -16},
    {-48, 20.8, -4}, {-144, 10.5, 16}, {12, 20.8, 20}, {-48, 20.8, 24}, {-24, 20.8, 28}, {48, 20.8, 32},
    {-144, 9.7, 40}, {-80, 18.1, 40}, {-116, 17.7, 44}, {-60, 18.3, 52}, {-96, 18.2, 56}, {-24, 20.8, 56},
    {-136, 9.8, 64}, {-24, 20.8, 80}, {8, 20.8, 92}, {-136, 9.1, 96}, {-12, 20.9, 104}, {20, 21.2, 112},
    {44, 21.0, 116}, {76, 44.1, 152}, {-4, 7.5, 232},
};
constexpr bool kMiddle[kSiteCount] = {
    true, true, false, false, false, false, false, false, false, false, false, false,
    false, true, true, true, true, true, true, true, true, true, true, true,
    true, true, true, true, true, true, false, false, false, true, false, true,
    false, false, false, false, true, false, false, false, false, true, false, true,
    true, false, false, true, false, false, false, false, false,
};
