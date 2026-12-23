#include "raylib.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr Color BG_COLOR       = {24, 26, 32, 255};
constexpr Color PANEL_COLOR    = {33, 37, 46, 255};
constexpr Color TEXT_PRIMARY   = {235, 240, 248, 255};
constexpr Color TEXT_MUTED     = {155, 164, 181, 255};
constexpr Color BAR_DEFAULT    = {76, 201, 240, 255};
constexpr Color BAR_COMPARE    = {255, 209, 102, 255};
constexpr Color BAR_SWAP       = {239, 71, 111, 255};
constexpr Color BAR_SORTED     = {6, 214, 160, 255};

constexpr int MIN_BARS = 10;
constexpr int MAX_BARS = 120;
constexpr int DEFAULT_BARS = 40;
constexpr int MIN_VAL = 5;
constexpr int MAX_VAL = 100;

struct BubbleSort {
    std::vector<int> values;
    std::mt19937 rng{std::random_device{}()};

    int pass = 0;          // Number of completed outer passes (last `pass` elements are sorted)
    int index = 0;         // Current inner loop index
    bool swappedInPass = false;

    int activeA = -1;      // First element being compared/swapped
    int activeB = -1;      // Second element being compared/swapped
    bool lastWasSwap = false;
    bool finished = false;

    long long comparisons = 0;
    long long swaps = 0;

    explicit BubbleSort(int count) { reset(count); }

    void reset(int count) {
        count = std::clamp(count, MIN_BARS, MAX_BARS);
        values.resize(static_cast<size_t>(count));
        std::uniform_int_distribution<int> dist(MIN_VAL, MAX_VAL);
        for (int& v : values) {
            v = dist(rng);
        }

        pass = 0;
        index = 0;
        swappedInPass = false;
        activeA = -1;
        activeB = -1;
        lastWasSwap = false;
        finished = (count <= 1);
        comparisons = 0;
        swaps = 0;
    }

    void step() {
        if (finished) return;

        const int n = static_cast<int>(values.size());
        activeA = index;
        activeB = index + 1;
        lastWasSwap = false;
        ++comparisons;

        if (values[static_cast<size_t>(index)] > values[static_cast<size_t>(index + 1)]) {
            std::swap(values[static_cast<size_t>(index)], values[static_cast<size_t>(index + 1)]);
            ++swaps;
            swappedInPass = true;
            lastWasSwap = true;
        }

        ++index;
        if (index >= n - 1 - pass) {
            index = 0;
            ++pass;
            if (!swappedInPass || pass >= n - 1) {
                finished = true;
                pass = n;
                activeA = -1;
                activeB = -1;
                lastWasSwap = false;
            } else {
                swappedInPass = false;
            }
        }
    }
};

void DrawLegendItem(int& x, int y, Color swatch, const char* label) {
    DrawRectangleRounded({static_cast<float>(x), static_cast<float>(y + 2), 14.0f, 14.0f}, 0.3f, 4, swatch);
    x += 20;
    DrawText(label, x, y, 16, TEXT_MUTED);
    x += MeasureText(label, 16) + 22;
}

}  // namespace

int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(1100, 650, "Bubble Sort Visualizer - raylib");
    SetTargetFPS(60);

    int barCount = DEFAULT_BARS;
    BubbleSort sorter(barCount);

    bool running = false;
    double stepsPerSec = 25.0;
    double stepAccumulator = 0.0;

    while (!WindowShouldClose()) {
        // --- Input handling ---
        if (IsKeyPressed(KEY_SPACE)) {
            if (sorter.finished) {
                sorter.reset(barCount);
                stepAccumulator = 0.0;
                running = true;
            } else {
                running = !running;
            }
        }

        if (IsKeyPressed(KEY_R)) {
            sorter.reset(barCount);
            stepAccumulator = 0.0;
            running = false;
        }

        if (IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_S)) {
            running = false;
            stepAccumulator = 0.0;
            sorter.step();
        }

        if (IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP)) {
            stepsPerSec = std::min(500.0, stepsPerSec * 1.25);
        }
        if (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN)) {
            stepsPerSec = std::max(1.0, stepsPerSec / 1.25);
        }

        if (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_RIGHT_BRACKET)) {
            barCount = std::min(MAX_BARS, barCount + 5);
            sorter.reset(barCount);
            stepAccumulator = 0.0;
            running = false;
        }
        if (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_LEFT_BRACKET)) {
            barCount = std::max(MIN_BARS, barCount - 5);
            sorter.reset(barCount);
            stepAccumulator = 0.0;
            running = false;
        }

        // --- Algorithm update ---
        if (running && !sorter.finished) {
            stepAccumulator += static_cast<double>(GetFrameTime()) * stepsPerSec;
            const int stepsToRun = static_cast<int>(stepAccumulator);
            stepAccumulator -= static_cast<double>(stepsToRun);
            for (int s = 0; s < stepsToRun && !sorter.finished; ++s) {
                sorter.step();
            }
            if (sorter.finished) {
                running = false;
            }
        }

        // --- Rendering ---
        const int w = GetScreenWidth();
        const int h = GetScreenHeight();

        const int headerH = 82;
        const int footerH = 44;
        const int padX = 28;
        const int padTop = 24;
        const int padBottom = 16;

        BeginDrawing();
        ClearBackground(BG_COLOR);

        // Header HUD
        DrawRectangle(0, 0, w, headerH, PANEL_COLOR);
        DrawLine(0, headerH, w, headerH, {52, 58, 72, 255});

        DrawText("BUBBLE SORT", padX, 14, 24, TEXT_PRIMARY);

        const char* statusText = sorter.finished ? "SORTED" : (running ? "RUNNING" : "PAUSED");
        const Color statusColor = sorter.finished ? BAR_SORTED : (running ? BAR_COMPARE : TEXT_MUTED);
        const int statusX = padX + MeasureText("BUBBLE SORT", 24) + 18;
        DrawText(statusText, statusX, 18, 18, statusColor);

        const std::string stats =
            "Size: " + std::to_string(barCount) +
            "   |   Pass: " + std::to_string(sorter.finished ? barCount : sorter.pass) +
            "   |   Comparisons: " + std::to_string(sorter.comparisons) +
            "   |   Swaps: " + std::to_string(sorter.swaps) +
            "   |   Speed: " + std::to_string(static_cast<int>(std::round(stepsPerSec))) + " steps/s";
        DrawText(stats.c_str(), padX, 48, 18, TEXT_MUTED);

        // Bars area
        const float chartX = static_cast<float>(padX);
        const float chartY = static_cast<float>(headerH + padTop);
        const float chartW = static_cast<float>(std::max(1, w - 2 * padX));
        const float chartH = static_cast<float>(std::max(1, h - headerH - footerH - padTop - padBottom));

        const int n = static_cast<int>(sorter.values.size());
        const float slotW = chartW / static_cast<float>(n);
        const float gap = (n > 70) ? 1.0f : 3.0f;
        const float barW = std::max(1.0f, slotW - gap);

        for (int idx = 0; idx < n; ++idx) {
            const int val = sorter.values[static_cast<size_t>(idx)];
            const float norm = static_cast<float>(val) / static_cast<float>(MAX_VAL);
            const float barH = std::max(4.0f, norm * chartH);
            const float x = chartX + static_cast<float>(idx) * slotW + gap * 0.5f;
            const float y = chartY + (chartH - barH);

            Color color = BAR_DEFAULT;
            if (sorter.finished) {
                color = BAR_SORTED;
            } else if (idx == sorter.activeA || idx == sorter.activeB) {
                color = sorter.lastWasSwap ? BAR_SWAP : BAR_COMPARE;
            } else if (idx >= n - sorter.pass) {
                color = BAR_SORTED;
            }

            DrawRectangleRounded({x, y, barW, barH}, 0.12f, 4, color);

            // Show numeric labels when bars are wide enough
            if (n <= 30 && barW >= 20.0f) {
                const std::string label = std::to_string(val);
                const int fontSize = 14;
                const int tw = MeasureText(label.c_str(), fontSize);
                DrawText(label.c_str(),
                         static_cast<int>(x + (barW - static_cast<float>(tw)) * 0.5f),
                         static_cast<int>(y) - 18,
                         fontSize,
                         TEXT_MUTED);
            }
        }

        // Footer bar (legend + controls)
        const int footerY = h - footerH;
        DrawRectangle(0, footerY, w, footerH, PANEL_COLOR);
        DrawLine(0, footerY, w, footerY, {52, 58, 72, 255});

        int lx = padX;
        const int ly = footerY + 13;
        DrawLegendItem(lx, ly, BAR_DEFAULT, "Unsorted");
        DrawLegendItem(lx, ly, BAR_COMPARE, "Compare");
        DrawLegendItem(lx, ly, BAR_SWAP, "Swap");
        DrawLegendItem(lx, ly, BAR_SORTED, "Sorted");

        const char* controls = "[SPACE] Play/Pause   [S/Right] Step   [R] Shuffle   [Up/Down] Speed   [-/+] Size";
        const int cw = MeasureText(controls, 15);
        if (w - padX - cw > lx + 12) {
            DrawText(controls, w - padX - cw, footerY + 14, 15, TEXT_MUTED);
        }

        EndDrawing();
    }

    CloseWindow();
    return 0;
}
