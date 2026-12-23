#include "raylib.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <random>
#include <string>

namespace {

// --- Theme palette ---
constexpr Color BG_COLOR        = {18, 20, 26, 255};
constexpr Color PANEL_BG        = {26, 29, 38, 255};
constexpr Color PANEL_BORDER    = {48, 54, 70, 255};
constexpr Color CELL_BG         = {34, 39, 52, 255};
constexpr Color CELL_SORTED_BG  = {24, 52, 46, 255};
constexpr Color TEXT_PRIMARY    = {236, 241, 248, 255};
constexpr Color TEXT_MUTED      = {148, 158, 178, 255};
constexpr Color TEXT_DIM        = {100, 110, 130, 255};

constexpr Color ACCENT_BLUE     = {76, 201, 240, 255};   // Read / address / pointer j
constexpr Color ACCENT_PURPLE   = {181, 137, 255, 255};  // Pointer j+1 / stack
constexpr Color ACCENT_YELLOW   = {255, 209, 102, 255};  // Compare / ALU / tmp
constexpr Color ACCENT_RED      = {239, 71, 111, 255};   // Write / swap
constexpr Color ACCENT_GREEN    = {6, 214, 160, 255};    // Sorted / true

constexpr int MIN_LEN = 4;
constexpr int MAX_LEN = 8;
constexpr int DEFAULT_LEN = 7;

enum class Phase {
    IDLE,
    LOAD_COMPARE,   // Load arr[j] & arr[j+1] into registers and compare
    SWAP_TO_TMP,    // tmp = arr[j]
    SWAP_B_TO_A,    // arr[j] = arr[j + 1]
    SWAP_TMP_TO_B,  // arr[j + 1] = tmp
    ADVANCE,        // j++ / next pass / early exit check
    DONE
};

struct BusLogEntry {
    std::string tag;
    std::string text;
    Color color;
};

std::string formatAddr(const void* ptr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(ptr)));
    return buf;
}

std::string formatShortAddr(const void* ptr) {
    auto addr = static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(ptr));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "..%04llx", addr & 0xFFFFULL);
    return buf;
}

template <typename T>
std::string formatBytesLE(const T& val) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(&val);
    std::string out;
    char buf[4];
    for (size_t i = 0; i < sizeof(T); ++i) {
        if (i > 0) out += ' ';
        std::snprintf(buf, sizeof(buf), "%02X", bytes[i]);
        out += buf;
    }
    return out;
}

float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Vector2 quadBezier(Vector2 p0, Vector2 p1, Vector2 p2, float t) {
    const float u = 1.0f - t;
    return {
        u * u * p0.x + 2.0f * u * t * p1.x + t * t * p2.x,
        u * u * p0.y + 2.0f * u * t * p1.y + t * t * p2.y
    };
}

struct MemoryBubbleSort {
    // Contiguous fixed-capacity array so &arr[k] are real adjacent 4-byte ints in memory
    std::array<int, MAX_LEN> arr{};
    int n = DEFAULT_LEN;

    // Live stack-frame locals (displayed with their real memory addresses)
    int pass = 0;
    int j = 0;
    int tmp = 0;
    bool swappedInPass = false;
    bool tmpValid = false;

    // Simulated CPU registers
    int regA = 0;
    int regB = 0;
    bool regsValid = false;
    bool needSwap = false;

    // State machine & micro-step animation
    Phase phase = Phase::IDLE;
    float animT = 1.0f;       // 0.0 -> 1.0 progress of current micro-step
    bool committed = true;    // Whether the current micro-step's memory mutation has landed
    int packetValue = 0;      // Value currently in flight on the memory bus
    int packetValueB = 0;     // Second value in flight during LOAD_COMPARE

    // Metrics & bus log
    long long memReads = 0;
    long long memWrites = 0;
    long long comparisons = 0;
    long long swaps = 0;
    std::deque<BusLogEntry> busLog;

    std::mt19937 rng{std::random_device{}()};

    explicit MemoryBubbleSort(int len) { reset(len); }

    void pushLog(const std::string& tag, const std::string& text, Color color) {
        busLog.push_front({tag, text, color});
        while (busLog.size() > 4) {
            busLog.pop_back();
        }
    }

    void reset(int len) {
        n = std::clamp(len, MIN_LEN, MAX_LEN);
        // Range 10..420 shows both 1-byte and 2-byte little-endian hex values nicely
        std::uniform_int_distribution<int> dist(10, 420);
        for (int i = 0; i < MAX_LEN; ++i) {
            arr[static_cast<size_t>(i)] = dist(rng);
        }

        pass = 0;
        j = 0;
        tmp = 0;
        swappedInPass = false;
        tmpValid = false;

        regA = 0;
        regB = 0;
        regsValid = false;
        needSwap = false;

        phase = (n <= 1) ? Phase::DONE : Phase::IDLE;
        animT = 1.0f;
        committed = true;

        memReads = 0;
        memWrites = 0;
        comparisons = 0;
        swaps = 0;

        busLog.clear();
        pushLog("INIT", "Allocated int arr[" + std::to_string(n) + "] at " + formatAddr(arr.data()), ACCENT_BLUE);
    }

    // Commits the actual memory read/write for the active micro-step
    void commitCurrentPhase() {
        if (committed) return;
        committed = true;

        switch (phase) {
            case Phase::LOAD_COMPARE: {
                regA = arr[static_cast<size_t>(j)];
                regB = arr[static_cast<size_t>(j + 1)];
                regsValid = true;
                memReads += 2;
                comparisons += 1;
                needSwap = (regA > regB);
                pushLog("CMP",
                        "READ &arr[" + std::to_string(j) + "]=" + std::to_string(regA) +
                            ", &arr[" + std::to_string(j + 1) + "]=" + std::to_string(regB) +
                            (needSwap ? "  -> SWAP" : "  -> OK"),
                        needSwap ? ACCENT_RED : ACCENT_GREEN);
                break;
            }
            case Phase::SWAP_TO_TMP: {
                tmp = arr[static_cast<size_t>(j)];
                tmpValid = true;
                memReads += 1;
                memWrites += 1;
                pushLog("WRITE",
                        "tmp [" + formatShortAddr(&tmp) + "] <- " + std::to_string(tmp) +
                            "  (" + formatBytesLE(tmp) + ")",
                        ACCENT_YELLOW);
                break;
            }
            case Phase::SWAP_B_TO_A: {
                arr[static_cast<size_t>(j)] = arr[static_cast<size_t>(j + 1)];
                memReads += 1;
                memWrites += 1;
                const int val = arr[static_cast<size_t>(j)];
                pushLog("WRITE",
                        "arr[" + std::to_string(j) + "] [" + formatShortAddr(&arr[static_cast<size_t>(j)]) +
                            "] <- " + std::to_string(val) + "  (" + formatBytesLE(val) + ")",
                        ACCENT_RED);
                break;
            }
            case Phase::SWAP_TMP_TO_B: {
                arr[static_cast<size_t>(j + 1)] = tmp;
                memReads += 1;
                memWrites += 1;
                swaps += 1;
                swappedInPass = true;
                const int val = arr[static_cast<size_t>(j + 1)];
                pushLog("WRITE",
                        "arr[" + std::to_string(j + 1) + "] [" + formatShortAddr(&arr[static_cast<size_t>(j + 1)]) +
                            "] <- " + std::to_string(val) + "  (" + formatBytesLE(val) + ")",
                        ACCENT_RED);
                break;
            }
            case Phase::ADVANCE: {
                ++j;
                if (j >= n - 1 - pass) {
                    j = 0;
                    ++pass;
                    if (!swappedInPass || pass >= n - 1) {
                        phase = Phase::DONE;
                        pass = n;
                        regsValid = false;
                        pushLog("DONE", "Array sorted in-place (0 extra heap bytes)", ACCENT_GREEN);
                    } else {
                        swappedInPass = false;
                        pushLog("PASS",
                                "Locked arr[" + std::to_string(n - pass) + "] at " +
                                    formatShortAddr(&arr[static_cast<size_t>(n - pass)]),
                                ACCENT_GREEN);
                    }
                }
                break;
            }
            case Phase::IDLE:
            case Phase::DONE:
                break;
        }
    }

    // Advances the state machine to the next micro-operation
    void nextMicroStep() {
        if (phase == Phase::DONE) return;

        // If user steps rapidly while an animation is mid-flight, finish committing it first
        if (!committed) {
            commitCurrentPhase();
            animT = 1.0f;
            if (phase == Phase::DONE) return;
        }

        switch (phase) {
            case Phase::IDLE:
            case Phase::ADVANCE:
                phase = Phase::LOAD_COMPARE;
                packetValue = arr[static_cast<size_t>(j)];
                packetValueB = arr[static_cast<size_t>(j + 1)];
                break;

            case Phase::LOAD_COMPARE:
                if (needSwap) {
                    phase = Phase::SWAP_TO_TMP;
                    packetValue = arr[static_cast<size_t>(j)];
                } else {
                    phase = Phase::ADVANCE;
                }
                break;

            case Phase::SWAP_TO_TMP:
                phase = Phase::SWAP_B_TO_A;
                packetValue = arr[static_cast<size_t>(j + 1)];
                break;

            case Phase::SWAP_B_TO_A:
                phase = Phase::SWAP_TMP_TO_B;
                packetValue = tmp;
                break;

            case Phase::SWAP_TMP_TO_B:
                phase = Phase::ADVANCE;
                break;

            case Phase::DONE:
                return;
        }

        animT = 0.0f;
        committed = false;

        // ADVANCE has no packet flight — commit immediately so pointers jump cleanly
        if (phase == Phase::ADVANCE) {
            commitCurrentPhase();
        }
    }

    void update(float dt, bool running, float speed) {
        if (phase == Phase::DONE) return;

        if (animT < 1.0f) {
            const float phaseMultiplier = (phase == Phase::ADVANCE) ? 2.2f : 1.0f;
            animT = std::min(1.0f, animT + dt * speed * phaseMultiplier);
            if (!committed && animT >= 0.78f) {
                commitCurrentPhase();
            }
        } else if (running) {
            nextMicroStep();
        }
    }

    int activeCodeLine() const {
        switch (phase) {
            case Phase::IDLE:          return 0;
            case Phase::LOAD_COMPARE:  return 4;  // if (arr[j] > arr[j + 1])
            case Phase::SWAP_TO_TMP:   return 5;  //     int tmp = arr[j];
            case Phase::SWAP_B_TO_A:   return 6;  //     arr[j] = arr[j + 1];
            case Phase::SWAP_TMP_TO_B: return 7;  //     arr[j + 1] = tmp;
            case Phase::ADVANCE:       return 3;  // for (int j = 0; ...)
            case Phase::DONE:          return 11; // // sorted
        }
        return -1;
    }
};

void DrawUpArrow(float x, float tipY, float baseY, Color color) {
    DrawLineEx({x, baseY}, {x, tipY + 6.0f}, 2.5f, color);
    DrawTriangle({x, tipY}, {x - 6.0f, tipY + 10.0f}, {x + 6.0f, tipY + 10.0f}, color);
}

void DrawPacket(Vector2 pos, int value, Color color) {
    const std::string valStr = std::to_string(value);
    const std::string hexStr = formatBytesLE(value);
    const float w = 114.0f;
    const float h = 44.0f;
    const Rectangle box = {pos.x - w * 0.5f, pos.y - h * 0.5f, w, h};

    DrawRectangleRounded({box.x + 2, box.y + 4, box.width, box.height}, 0.25f, 6, {0, 0, 0, 110});
    DrawRectangleRounded(box, 0.25f, 6, BG_COLOR);
    DrawRectangleRoundedLinesEx(box, 0.25f, 6, 2.5f, color);

    const int vw = MeasureText(valStr.c_str(), 18);
    DrawText(valStr.c_str(), static_cast<int>(pos.x - vw * 0.5f), static_cast<int>(box.y + 5), 18, color);

    const int hw = MeasureText(hexStr.c_str(), 11);
    DrawText(hexStr.c_str(), static_cast<int>(pos.x - hw * 0.5f), static_cast<int>(box.y + 26), 11, TEXT_MUTED);
}

void DrawLegend(int& x, int y, Color c, const char* text) {
    DrawRectangleRounded({static_cast<float>(x), static_cast<float>(y + 2), 13.0f, 13.0f}, 0.3f, 4, c);
    x += 19;
    DrawText(text, x, y, 15, TEXT_MUTED);
    x += MeasureText(text, 15) + 18;
}

}  // namespace

int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(1280, 760, "Bubble Sort - Low-Level Memory Manipulation Visualizer");
    SetTargetFPS(60);

    int arrayLen = DEFAULT_LEN;
    MemoryBubbleSort vm(arrayLen);

    bool running = false;
    float speed = 1.1f;  // Micro-steps per second

    const std::array<const char*, 12> codeLines = {
        "void bubble_sort(int* arr, int n) {",
        "  for (int pass = 0; pass < n - 1; ++pass) {",
        "    bool swapped = false;",
        "    for (int j = 0; j < n - 1 - pass; ++j) {",
        "      if (arr[j] > arr[j + 1]) {       // LOAD & CMP",
        "        int tmp = arr[j];              // WRITE stack",
        "        arr[j] = arr[j + 1];           // OVERWRITE [j]",
        "        arr[j + 1] = tmp;              // WRITE [j+1]",
        "        swapped = true;",
        "      }",
        "    }",
        "    if (!swapped) break;               // DONE",
    };

    while (!WindowShouldClose()) {
        // --- Input ---
        if (IsKeyPressed(KEY_SPACE)) {
            if (vm.phase == Phase::DONE) {
                vm.reset(arrayLen);
                running = true;
            } else {
                running = !running;
                if (running && vm.phase == Phase::IDLE) {
                    vm.nextMicroStep();
                }
            }
        }

        if (IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_S)) {
            running = false;
            vm.nextMicroStep();
        }

        if (IsKeyPressed(KEY_R)) {
            running = false;
            vm.reset(arrayLen);
        }

        if (IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP)) {
            speed = std::min(8.0f, speed * 1.25f);
        }
        if (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN)) {
            speed = std::max(0.25f, speed / 1.25f);
        }

        if (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_RIGHT_BRACKET)) {
            arrayLen = std::min(MAX_LEN, arrayLen + 1);
            running = false;
            vm.reset(arrayLen);
        }
        if (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_LEFT_BRACKET)) {
            arrayLen = std::max(MIN_LEN, arrayLen - 1);
            running = false;
            vm.reset(arrayLen);
        }

        vm.update(GetFrameTime(), running, speed);
        if (vm.phase == Phase::DONE) {
            running = false;
        }

        // --- Layout ---
        const int W = GetScreenWidth();
        const int H = GetScreenHeight();
        const int pad = 24;
        const int headerH = 70;
        const int footerH = 42;

        BeginDrawing();
        ClearBackground(BG_COLOR);

        // ============================================================
        // 1. HEADER HUD
        // ============================================================
        DrawRectangle(0, 0, W, headerH, PANEL_BG);
        DrawLine(0, headerH, W, headerH, PANEL_BORDER);

        DrawText("BUBBLE SORT // MEMORY VIEW", pad, 12, 22, TEXT_PRIMARY);

        const char* statusText = (vm.phase == Phase::DONE) ? "SORTED"
                                 : running                 ? "RUNNING"
                                 : (vm.phase == Phase::IDLE) ? "READY"
                                                             : "STEPPING";
        const Color statusCol = (vm.phase == Phase::DONE) ? ACCENT_GREEN
                                : running                 ? ACCENT_YELLOW
                                                          : ACCENT_BLUE;
        const int statusX = pad + MeasureText("BUBBLE SORT // MEMORY VIEW", 22) + 18;
        DrawText(statusText, statusX, 15, 17, statusCol);

        char speedBuf[32];
        std::snprintf(speedBuf, sizeof(speedBuf), "%.2fx", static_cast<double>(speed));
        const std::string hudStats =
            "Reads: " + std::to_string(vm.memReads) +
            "   |   Writes: " + std::to_string(vm.memWrites) +
            "   |   Comparisons: " + std::to_string(vm.comparisons) +
            "   |   Swaps: " + std::to_string(vm.swaps) +
            "   |   Speed: " + speedBuf;
        DrawText(hudStats.c_str(), pad, 42, 16, TEXT_MUTED);

        // ============================================================
        // 2. CONTIGUOUS ARRAY MEMORY STRIP
        // ============================================================
        const float stripTop = static_cast<float>(headerH + 14);
        const float stripH = 224.0f;
        const Rectangle stripPanel = {
            static_cast<float>(pad), stripTop,
            static_cast<float>(W - 2 * pad), stripH
        };
        DrawRectangleRounded(stripPanel, 0.04f, 6, PANEL_BG);
        DrawRectangleRoundedLinesEx(stripPanel, 0.04f, 6, 1.5f, PANEL_BORDER);

        const std::string memBanner =
            "CONTIGUOUS ARRAY IN RAM   |   base = " + formatAddr(vm.arr.data()) +
            "   |   sizeof(int) = " + std::to_string(sizeof(int)) + " bytes (Little-Endian)" +
            "   |   total = " + std::to_string(static_cast<size_t>(vm.n) * sizeof(int)) + " bytes";
        DrawText(memBanner.c_str(), pad + 16, static_cast<int>(stripTop) + 12, 15, TEXT_MUTED);

        const float cellsAreaX = stripPanel.x + 18.0f;
        const float cellsAreaW = stripPanel.width - 36.0f;
        const float cellGap = 18.0f;
        const float cellW = (cellsAreaW - cellGap * static_cast<float>(vm.n - 1)) / static_cast<float>(vm.n);
        const float cellY = stripTop + 44.0f;
        const float cellH = 114.0f;

        std::array<Vector2, MAX_LEN> cellCenter{};
        std::array<Vector2, MAX_LEN> cellTopCenter{};
        std::array<Vector2, MAX_LEN> cellBottomCenter{};

        const bool pointersActive = (vm.phase != Phase::IDLE && vm.phase != Phase::DONE);

        for (int i = 0; i < vm.n; ++i) {
            const float cx = cellsAreaX + static_cast<float>(i) * (cellW + cellGap);
            const Rectangle cell = {cx, cellY, cellW, cellH};
            cellCenter[static_cast<size_t>(i)] = {cx + cellW * 0.5f, cellY + cellH * 0.5f};
            cellTopCenter[static_cast<size_t>(i)] = {cx + cellW * 0.5f, cellY};
            cellBottomCenter[static_cast<size_t>(i)] = {cx + cellW * 0.5f, cellY + cellH};

            const bool isSorted = (vm.phase == Phase::DONE) || (i >= vm.n - vm.pass);
            const bool isJ = pointersActive && (i == vm.j);
            const bool isJ1 = pointersActive && (i == vm.j + 1);

            Color fill = isSorted ? CELL_SORTED_BG : CELL_BG;
            Color border = isSorted ? ACCENT_GREEN : PANEL_BORDER;
            float borderW = isSorted ? 2.0f : 1.5f;
            const char* rwBadge = nullptr;
            Color badgeCol = TEXT_MUTED;

            if (isJ) {
                if (vm.phase == Phase::LOAD_COMPARE) {
                    border = ACCENT_BLUE;
                    borderW = 2.5f;
                    rwBadge = "READ";
                    badgeCol = ACCENT_BLUE;
                } else if (vm.phase == Phase::SWAP_TO_TMP) {
                    border = ACCENT_YELLOW;
                    borderW = 2.5f;
                    rwBadge = "READ -> tmp";
                    badgeCol = ACCENT_YELLOW;
                } else if (vm.phase == Phase::SWAP_B_TO_A) {
                    border = ACCENT_RED;
                    borderW = 3.0f;
                    rwBadge = "OVERWRITE";
                    badgeCol = ACCENT_RED;
                } else {
                    border = ACCENT_BLUE;
                    borderW = 2.0f;
                }
            } else if (isJ1) {
                if (vm.phase == Phase::LOAD_COMPARE) {
                    border = ACCENT_PURPLE;
                    borderW = 2.5f;
                    rwBadge = "READ";
                    badgeCol = ACCENT_PURPLE;
                } else if (vm.phase == Phase::SWAP_B_TO_A) {
                    border = ACCENT_YELLOW;
                    borderW = 2.5f;
                    rwBadge = "READ";
                    badgeCol = ACCENT_YELLOW;
                } else if (vm.phase == Phase::SWAP_TMP_TO_B) {
                    border = ACCENT_RED;
                    borderW = 3.0f;
                    rwBadge = "WRITE <- tmp";
                    badgeCol = ACCENT_RED;
                } else {
                    border = ACCENT_PURPLE;
                    borderW = 2.0f;
                }
            } else if (isSorted) {
                rwBadge = "LOCKED";
                badgeCol = ACCENT_GREEN;
            }

            // Highlight duplicate state during SWAP_B_TO_A after commit
            const bool isDuplicateMoment =
                (vm.phase == Phase::SWAP_B_TO_A && vm.committed && (isJ || isJ1));
            if (isDuplicateMoment) {
                fill = {58, 30, 42, 255};
            }

            DrawRectangleRounded(cell, 0.10f, 6, fill);
            DrawRectangleRoundedLinesEx(cell, 0.10f, 6, borderW, border);

            // Top row inside cell: index & offset
            const std::string idxLabel = "arr[" + std::to_string(i) + "]";
            DrawText(idxLabel.c_str(), static_cast<int>(cx + 10), static_cast<int>(cellY + 8), 14, TEXT_PRIMARY);

            char offBuf[16];
            std::snprintf(offBuf, sizeof(offBuf), "+0x%02X", static_cast<unsigned>(i * sizeof(int)));
            const int ow = MeasureText(offBuf, 13);
            DrawText(offBuf, static_cast<int>(cx + cellW - ow - 10), static_cast<int>(cellY + 8), 13, TEXT_DIM);

            // Real address
            const std::string addrStr = formatShortAddr(&vm.arr[static_cast<size_t>(i)]);
            const int aw = MeasureText(addrStr.c_str(), 13);
            DrawText(addrStr.c_str(),
                     static_cast<int>(cx + (cellW - static_cast<float>(aw)) * 0.5f),
                     static_cast<int>(cellY + 26),
                     13, ACCENT_BLUE);

            // Decimal value
            const int val = vm.arr[static_cast<size_t>(i)];
            const std::string valStr = std::to_string(val);
            const int vw = MeasureText(valStr.c_str(), 30);
            DrawText(valStr.c_str(),
                     static_cast<int>(cx + (cellW - static_cast<float>(vw)) * 0.5f),
                     static_cast<int>(cellY + 46),
                     30, TEXT_PRIMARY);

            // Raw 4-byte little-endian hex dump
            const std::string bytesStr = formatBytesLE(val);
            const int bw = MeasureText(bytesStr.c_str(), 13);
            DrawRectangle(static_cast<int>(cx + 8), static_cast<int>(cellY + 84),
                          static_cast<int>(cellW - 16), 22, {20, 23, 31, 255});
            DrawText(bytesStr.c_str(),
                     static_cast<int>(cx + (cellW - static_cast<float>(bw)) * 0.5f),
                     static_cast<int>(cellY + 89),
                     13, isSorted ? ACCENT_GREEN : TEXT_MUTED);

            // Action badge above cell
            if (rwBadge != nullptr) {
                const int rw = MeasureText(rwBadge, 12);
                DrawText(rwBadge,
                         static_cast<int>(cx + (cellW - static_cast<float>(rw)) * 0.5f),
                         static_cast<int>(cellY - 15),
                         12, badgeCol);
            }

            // Contiguous +4B stride link between adjacent cells
            if (i < vm.n - 1) {
                const float midX = cx + cellW + cellGap * 0.5f;
                const float midY = cellY + cellH * 0.5f;
                DrawLineEx({cx + cellW + 2.0f, midY}, {cx + cellW + cellGap - 2.0f, midY}, 1.5f, PANEL_BORDER);
                DrawText("+4", static_cast<int>(midX - 6), static_cast<int>(midY - 14), 10, TEXT_DIM);
            }
        }

        // Pointer arrows under active cells
        if (pointersActive && vm.j + 1 < vm.n) {
            const float ptrBaseY = cellY + cellH + 34.0f;
            const Vector2 bJ = cellBottomCenter[static_cast<size_t>(vm.j)];
            const Vector2 bJ1 = cellBottomCenter[static_cast<size_t>(vm.j + 1)];

            DrawUpArrow(bJ.x, bJ.y + 4.0f, ptrBaseY, ACCENT_BLUE);
            const std::string jTag = "j=" + std::to_string(vm.j) + " (base+" + std::to_string(vm.j * 4) + ")";
            const int jw = MeasureText(jTag.c_str(), 13);
            DrawText(jTag.c_str(), static_cast<int>(bJ.x - jw * 0.5f), static_cast<int>(ptrBaseY + 4), 13, ACCENT_BLUE);

            DrawUpArrow(bJ1.x, bJ1.y + 4.0f, ptrBaseY, ACCENT_PURPLE);
            const std::string j1Tag = "j+1=" + std::to_string(vm.j + 1) + " (base+" + std::to_string((vm.j + 1) * 4) + ")";
            const int j1w = MeasureText(j1Tag.c_str(), 13);
            DrawText(j1Tag.c_str(), static_cast<int>(bJ1.x - j1w * 0.5f), static_cast<int>(ptrBaseY + 4), 13, ACCENT_PURPLE);
        } else if (vm.phase == Phase::IDLE) {
            const char* hint = "Press [SPACE] to run or [S / Right Arrow] to step through each memory operation";
            const int hw = MeasureText(hint, 16);
            DrawText(hint, (W - hw) / 2, static_cast<int>(cellY + cellH + 22), 16, ACCENT_YELLOW);
        } else if (vm.phase == Phase::DONE) {
            const char* doneMsg = "All elements are sorted in-place inside the original memory block! Press [R] to shuffle.";
            const int dw = MeasureText(doneMsg, 16);
            DrawText(doneMsg, (W - dw) / 2, static_cast<int>(cellY + cellH + 22), 16, ACCENT_GREEN);
        }

        // ============================================================
        // 3. LOWER TWO-COLUMN LAYOUT
        // ============================================================
        const float lowerTop = stripTop + stripH + 14.0f;
        const float lowerH = std::max(220.0f, static_cast<float>(H - footerH - 12) - lowerTop);
        const float colGap = 16.0f;
        const float leftW = (static_cast<float>(W - 2 * pad) - colGap) * 0.52f;
        const float rightX = static_cast<float>(pad) + leftW + colGap;
        const float rightW = static_cast<float>(W - pad) - rightX;

        // --- LEFT TOP: CPU REGISTERS & ALU ---
        const float cpuH = 122.0f;
        const Rectangle cpuPanel = {static_cast<float>(pad), lowerTop, leftW, cpuH};
        DrawRectangleRounded(cpuPanel, 0.05f, 6, PANEL_BG);
        DrawRectangleRoundedLinesEx(cpuPanel, 0.05f, 6, 1.5f, PANEL_BORDER);
        DrawText("CPU REGISTERS & ALU", static_cast<int>(cpuPanel.x + 16), static_cast<int>(cpuPanel.y + 10), 15, TEXT_MUTED);

        const float regW = (leftW - 36.0f - 130.0f) * 0.5f;
        const float regY = cpuPanel.y + 38.0f;
        const float regH = 68.0f;
        const Rectangle regABox = {cpuPanel.x + 16.0f, regY, regW, regH};
        const Rectangle aluBox  = {regABox.x + regW + 12.0f, regY + 6.0f, 106.0f, regH - 12.0f};
        const Rectangle regBBox = {aluBox.x + aluBox.width + 12.0f, regY, regW, regH};

        const Vector2 regACenter = {regABox.x + regABox.width * 0.5f, regABox.y + regABox.height * 0.5f};
        const Vector2 regBCenter = {regBBox.x + regBBox.width * 0.5f, regBBox.y + regBBox.height * 0.5f};

        const bool cmpActive = (vm.phase == Phase::LOAD_COMPARE);

        // REG A
        DrawRectangleRounded(regABox, 0.12f, 6, CELL_BG);
        DrawRectangleRoundedLinesEx(regABox, 0.12f, 6, cmpActive ? 2.5f : 1.5f,
                                    cmpActive ? ACCENT_BLUE : PANEL_BORDER);
        DrawText("REG A  (eax)", static_cast<int>(regABox.x + 10), static_cast<int>(regABox.y + 6), 12, ACCENT_BLUE);
        const std::string regAStr = vm.regsValid ? std::to_string(vm.regA) : "--";
        DrawText(regAStr.c_str(), static_cast<int>(regABox.x + 10), static_cast<int>(regABox.y + 24), 24, TEXT_PRIMARY);
        if (vm.regsValid) {
            DrawText(formatBytesLE(vm.regA).c_str(),
                     static_cast<int>(regABox.x + 10), static_cast<int>(regABox.y + 50), 11, TEXT_DIM);
        }

        // ALU comparator
        const Color aluCol = !vm.regsValid ? PANEL_BORDER
                             : vm.needSwap ? ACCENT_RED
                                           : ACCENT_GREEN;
        DrawRectangleRounded(aluBox, 0.16f, 6, {20, 23, 31, 255});
        DrawRectangleRoundedLinesEx(aluBox, 0.16f, 6, 2.0f, aluCol);
        const char* cmpOp = "A > B ?";
        DrawText(cmpOp,
                 static_cast<int>(aluBox.x + (aluBox.width - MeasureText(cmpOp, 14)) * 0.5f),
                 static_cast<int>(aluBox.y + 9), 14, TEXT_MUTED);
        const char* cmpRes = !vm.regsValid ? "---" : (vm.needSwap ? "TRUE (SWAP)" : "FALSE (OK)");
        DrawText(cmpRes,
                 static_cast<int>(aluBox.x + (aluBox.width - MeasureText(cmpRes, 13)) * 0.5f),
                 static_cast<int>(aluBox.y + 31), 13, aluCol);

        // REG B
        DrawRectangleRounded(regBBox, 0.12f, 6, CELL_BG);
        DrawRectangleRoundedLinesEx(regBBox, 0.12f, 6, cmpActive ? 2.5f : 1.5f,
                                    cmpActive ? ACCENT_PURPLE : PANEL_BORDER);
        DrawText("REG B  (ebx)", static_cast<int>(regBBox.x + 10), static_cast<int>(regBBox.y + 6), 12, ACCENT_PURPLE);
        const std::string regBStr = vm.regsValid ? std::to_string(vm.regB) : "--";
        DrawText(regBStr.c_str(), static_cast<int>(regBBox.x + 10), static_cast<int>(regBBox.y + 24), 24, TEXT_PRIMARY);
        if (vm.regsValid) {
            DrawText(formatBytesLE(vm.regB).c_str(),
                     static_cast<int>(regBBox.x + 10), static_cast<int>(regBBox.y + 50), 11, TEXT_DIM);
        }

        // --- LEFT BOTTOM: STACK FRAME (LOCALS) ---
        const float stackY = lowerTop + cpuH + 12.0f;
        const float stackH = lowerH - cpuH - 12.0f;
        const Rectangle stackPanel = {static_cast<float>(pad), stackY, leftW, stackH};
        DrawRectangleRounded(stackPanel, 0.05f, 6, PANEL_BG);
        DrawRectangleRoundedLinesEx(stackPanel, 0.05f, 6, 1.5f, PANEL_BORDER);
        DrawText("STACK FRAME (LOCAL VARIABLES)", static_cast<int>(stackPanel.x + 16), static_cast<int>(stackPanel.y + 12), 15, TEXT_MUTED);

        const float tableY = stackPanel.y + 38.0f;
        const int colVar  = static_cast<int>(stackPanel.x + 18);
        const int colAddr = static_cast<int>(stackPanel.x + 145);
        const int colVal  = static_cast<int>(stackPanel.x + 315);
        const int colHex  = static_cast<int>(stackPanel.x + 420);

        DrawText("Variable", colVar, static_cast<int>(tableY), 13, TEXT_DIM);
        DrawText("Stack Addr", colAddr, static_cast<int>(tableY), 13, TEXT_DIM);
        DrawText("Value", colVal, static_cast<int>(tableY), 13, TEXT_DIM);
        DrawText("Raw Bytes (LE)", colHex, static_cast<int>(tableY), 13, TEXT_DIM);
        DrawLine(static_cast<int>(stackPanel.x + 14), static_cast<int>(tableY + 19),
                 static_cast<int>(stackPanel.x + stackPanel.width - 14), static_cast<int>(tableY + 19), PANEL_BORDER);

        const bool tmpActive = (vm.phase == Phase::SWAP_TO_TMP ||
                                vm.phase == Phase::SWAP_B_TO_A ||
                                vm.phase == Phase::SWAP_TMP_TO_B);

        struct StackRow {
            const char* name;
            std::string addr;
            std::string val;
            std::string hex;
            bool highlight;
            Color accent;
        };

        const std::array<StackRow, 5> rows = {{
            {"int tmp",
             formatAddr(&vm.tmp),
             vm.tmpValid ? std::to_string(vm.tmp) : "<unused>",
             vm.tmpValid ? formatBytesLE(vm.tmp) : "-- -- -- --",
             tmpActive, ACCENT_YELLOW},
            {"int j",
             formatAddr(&vm.j),
             std::to_string(vm.j),
             formatBytesLE(vm.j),
             vm.phase == Phase::ADVANCE, ACCENT_BLUE},
            {"int pass",
             formatAddr(&vm.pass),
             std::to_string(vm.pass),
             formatBytesLE(vm.pass),
             false, TEXT_PRIMARY},
            {"int n",
             formatAddr(&vm.n),
             std::to_string(vm.n),
             formatBytesLE(vm.n),
             false, TEXT_PRIMARY},
            {"bool swapped",
             formatAddr(&vm.swappedInPass),
             vm.swappedInPass ? "true" : "false",
             formatBytesLE(vm.swappedInPass),
             vm.phase == Phase::SWAP_TMP_TO_B, ACCENT_GREEN},
        }};

        Vector2 tmpTargetPos = {stackPanel.x + leftW * 0.5f, tableY + 40.0f};
        const float rowStep = std::min(38.0f, (stackH - 68.0f) / static_cast<float>(rows.size()));

        for (size_t r = 0; r < rows.size(); ++r) {
            const float ry = tableY + 26.0f + static_cast<float>(r) * rowStep;
            const Rectangle rowRect = {stackPanel.x + 12.0f, ry, stackPanel.width - 24.0f, rowStep - 4.0f};

            if (r == 0) {
                tmpTargetPos = {rowRect.x + rowRect.width * 0.55f, rowRect.y + rowRect.height * 0.5f};
            }

            if (rows[r].highlight) {
                DrawRectangleRounded(rowRect, 0.16f, 4, {54, 48, 30, 255});
                DrawRectangleRoundedLinesEx(rowRect, 0.16f, 4, 1.8f, rows[r].accent);
            } else {
                DrawRectangleRounded(rowRect, 0.16f, 4, {22, 25, 33, 255});
            }

            const int textY = static_cast<int>(ry + (rowRect.height - 15.0f) * 0.5f);
            DrawText(rows[r].name, colVar, textY, 15, rows[r].highlight ? rows[r].accent : TEXT_PRIMARY);
            DrawText(rows[r].addr.c_str(), colAddr, textY + 1, 13, TEXT_MUTED);
            DrawText(rows[r].val.c_str(), colVal, textY, 15, rows[r].highlight ? rows[r].accent : TEXT_PRIMARY);
            DrawText(rows[r].hex.c_str(), colHex, textY + 1, 13, TEXT_MUTED);
        }

        // --- RIGHT TOP: LIVE C++ EXECUTION TRACE ---
        const float logH = 118.0f;
        const float codeH = lowerH - logH - 12.0f;
        const Rectangle codePanel = {rightX, lowerTop, rightW, codeH};
        DrawRectangleRounded(codePanel, 0.05f, 6, PANEL_BG);
        DrawRectangleRoundedLinesEx(codePanel, 0.05f, 6, 1.5f, PANEL_BORDER);
        DrawText("EXECUTION TRACE (IN-PLACE SWAP)", static_cast<int>(codePanel.x + 16), static_cast<int>(codePanel.y + 10), 15, TEXT_MUTED);

        const int activeLine = vm.activeCodeLine();
        const float lineStartY = codePanel.y + 34.0f;
        const float lineH = std::min(19.5f, (codeH - 42.0f) / static_cast<float>(codeLines.size()));

        for (size_t i = 0; i < codeLines.size(); ++i) {
            const float ly = lineStartY + static_cast<float>(i) * lineH;
            const bool isCurrent = (static_cast<int>(i) == activeLine);
            if (isCurrent) {
                Color hl = ACCENT_BLUE;
                if (vm.phase == Phase::SWAP_TO_TMP) hl = ACCENT_YELLOW;
                else if (vm.phase == Phase::SWAP_B_TO_A || vm.phase == Phase::SWAP_TMP_TO_B) hl = ACCENT_RED;
                else if (vm.phase == Phase::DONE) hl = ACCENT_GREEN;

                DrawRectangle(static_cast<int>(codePanel.x + 10), static_cast<int>(ly - 1),
                              static_cast<int>(codePanel.width - 20), static_cast<int>(lineH),
                              {hl.r, hl.g, hl.b, 38});
                DrawText(">", static_cast<int>(codePanel.x + 14), static_cast<int>(ly + 1), 14, hl);
                DrawText(codeLines[i], static_cast<int>(codePanel.x + 28), static_cast<int>(ly + 1), 14, TEXT_PRIMARY);
            } else {
                DrawText(codeLines[i], static_cast<int>(codePanel.x + 28), static_cast<int>(ly + 1), 14, TEXT_MUTED);
            }
        }

        // --- RIGHT BOTTOM: MEMORY BUS LOG ---
        const float logY = lowerTop + codeH + 12.0f;
        const Rectangle logPanel = {rightX, logY, rightW, logH};
        DrawRectangleRounded(logPanel, 0.05f, 6, PANEL_BG);
        DrawRectangleRoundedLinesEx(logPanel, 0.05f, 6, 1.5f, PANEL_BORDER);
        DrawText("MEMORY BUS LOG (LATEST FIRST)", static_cast<int>(logPanel.x + 16), static_cast<int>(logPanel.y + 10), 15, TEXT_MUTED);

        for (size_t i = 0; i < vm.busLog.size(); ++i) {
            const float ly = logPanel.y + 34.0f + static_cast<float>(i) * 19.0f;
            const auto& entry = vm.busLog[i];
            const unsigned char alpha = (i == 0) ? 255 : static_cast<unsigned char>(190 - i * 35);
            Color tc = entry.color;
            tc.a = alpha;
            Color mc = TEXT_PRIMARY;
            mc.a = alpha;

            DrawText(entry.tag.c_str(), static_cast<int>(logPanel.x + 16), static_cast<int>(ly), 13, tc);
            DrawText(entry.text.c_str(), static_cast<int>(logPanel.x + 76), static_cast<int>(ly), 13, mc);
        }

        // ============================================================
        // 4. ANIMATED DATA BUS PACKETS (OVERLAY)
        // ============================================================
        if (vm.animT < 1.0f && vm.j + 1 < vm.n) {
            const float t = smoothstep(vm.animT);

            if (vm.phase == Phase::LOAD_COMPARE) {
                const Vector2 pA = cellCenter[static_cast<size_t>(vm.j)];
                const Vector2 pB = cellCenter[static_cast<size_t>(vm.j + 1)];
                const Vector2 midA = {(pA.x + regACenter.x) * 0.5f - 40.0f, (pA.y + regACenter.y) * 0.5f};
                const Vector2 midB = {(pB.x + regBCenter.x) * 0.5f + 40.0f, (pB.y + regBCenter.y) * 0.5f};

                const Vector2 posA = quadBezier(pA, midA, regACenter, t);
                const Vector2 posB = quadBezier(pB, midB, regBCenter, t);
                DrawLineEx(pA, posA, 2.0f, {ACCENT_BLUE.r, ACCENT_BLUE.g, ACCENT_BLUE.b, 140});
                DrawLineEx(pB, posB, 2.0f, {ACCENT_PURPLE.r, ACCENT_PURPLE.g, ACCENT_PURPLE.b, 140});
                DrawPacket(posA, vm.packetValue, ACCENT_BLUE);
                DrawPacket(posB, vm.packetValueB, ACCENT_PURPLE);
            } else if (vm.phase == Phase::SWAP_TO_TMP) {
                const Vector2 from = cellCenter[static_cast<size_t>(vm.j)];
                const Vector2 ctrl = {(from.x + tmpTargetPos.x) * 0.5f - 60.0f, (from.y + tmpTargetPos.y) * 0.5f};
                const Vector2 pos = quadBezier(from, ctrl, tmpTargetPos, t);
                DrawLineEx(from, pos, 2.5f, {ACCENT_YELLOW.r, ACCENT_YELLOW.g, ACCENT_YELLOW.b, 170});
                DrawPacket(pos, vm.packetValue, ACCENT_YELLOW);
            } else if (vm.phase == Phase::SWAP_B_TO_A) {
                const Vector2 from = cellTopCenter[static_cast<size_t>(vm.j + 1)];
                const Vector2 to   = cellTopCenter[static_cast<size_t>(vm.j)];
                const Vector2 ctrl = {(from.x + to.x) * 0.5f, from.y - 54.0f};
                const Vector2 pos = quadBezier(from, ctrl, to, t);
                DrawLineEx(from, pos, 2.5f, {ACCENT_RED.r, ACCENT_RED.g, ACCENT_RED.b, 180});
                DrawPacket(pos, vm.packetValue, ACCENT_RED);
            } else if (vm.phase == Phase::SWAP_TMP_TO_B) {
                const Vector2 to = cellCenter[static_cast<size_t>(vm.j + 1)];
                const Vector2 ctrl = {(tmpTargetPos.x + to.x) * 0.5f + 70.0f, (tmpTargetPos.y + to.y) * 0.5f};
                const Vector2 pos = quadBezier(tmpTargetPos, ctrl, to, t);
                DrawLineEx(tmpTargetPos, pos, 2.5f, {ACCENT_RED.r, ACCENT_RED.g, ACCENT_RED.b, 180});
                DrawPacket(pos, vm.packetValue, ACCENT_RED);
            }
        }

        // ============================================================
        // 5. FOOTER BAR
        // ============================================================
        const int footerY = H - footerH;
        DrawRectangle(0, footerY, W, footerH, PANEL_BG);
        DrawLine(0, footerY, W, footerY, PANEL_BORDER);

        int lx = pad;
        const int ly = footerY + 13;
        DrawLegend(lx, ly, ACCENT_BLUE, "Read / j");
        DrawLegend(lx, ly, ACCENT_PURPLE, "j+1");
        DrawLegend(lx, ly, ACCENT_YELLOW, "tmp / Copy");
        DrawLegend(lx, ly, ACCENT_RED, "Write");
        DrawLegend(lx, ly, ACCENT_GREEN, "Locked");

        const char* controls = "[SPACE] Play/Pause   [S/Right] Micro-Step   [R] Shuffle   [Up/Down] Speed   [-/+] Size (4-8)";
        const int cw = MeasureText(controls, 14);
        if (W - pad - cw > lx + 10) {
            DrawText(controls, W - pad - cw, footerY + 14, 14, TEXT_MUTED);
        }

        EndDrawing();
    }

    CloseWindow();
    return 0;
}
