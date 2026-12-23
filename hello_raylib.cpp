#include "raylib.h"

int main(void)
{
    InitWindow(800, 450, "raylib - Hello World");
    SetTargetFPS(60);

    while (!WindowShouldClose())
    {
        BeginDrawing();
        ClearBackground(RAYWHITE);
        DrawText("Hello, raylib!", 280, 200, 32, DARKGRAY);
        EndDrawing();
    }

    CloseWindow();
    return 0;
}