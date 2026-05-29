/*
 * ESP32 DOOM-style Raycaster
 * ──────────────────────────
 * Hardware:
 *   • ESP32 dev board
 *   • 128×64 SSD1306 OLED  (I²C: SDA=21, SCL=22)
 *   • LEFT  button on GPIO4  (INPUT_PULLUP)
 *   • RIGHT button on GPIO5  (INPUT_PULLUP)
 *   • FORWARD button on GPIO18 (optional)
 *   • BACK    button on GPIO19 (optional)
 *
 * This is a genuine DDA raycaster – the same algorithm that powered
 * Wolfenstein 3D and inspired Doom's renderer.
 */

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>
#include "config.h"

// ─── Display ────────────────────────────────────────────────────────────────
Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

// ─── Map (1 = wall, 0 = floor) ──────────────────────────────────────────────
// 16×16 level that looks like a Doom E1M1 inspired layout
static const uint8_t worldMap[MAP_H][MAP_W] PROGMEM = {
  {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
  {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
  {1,0,1,1,0,1,1,1,0,1,1,0,1,0,0,1},
  {1,0,1,0,0,0,0,1,0,1,0,0,1,0,0,1},
  {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
  {1,0,1,0,1,1,0,1,1,1,0,1,0,0,1,1},
  {1,0,1,0,0,0,0,0,0,0,0,1,0,0,0,1},
  {1,0,1,1,0,1,0,1,0,1,1,1,1,0,0,1},
  {1,0,0,0,0,1,0,1,0,0,0,0,0,0,0,1},
  {1,0,1,0,0,0,0,0,0,0,0,0,1,0,1,1},
  {1,0,1,1,0,1,1,0,1,1,0,1,1,0,0,1},
  {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
  {1,1,1,0,1,1,0,1,0,1,1,0,1,1,0,1},
  {1,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1},
  {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
  {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
};

// ─── Player state ────────────────────────────────────────────────────────────
struct Player {
  float x   = 3.5f;   // world position
  float y   = 4.5f;
  float angle = 0.0f; // radians, 0 = facing +X
} player;

// ─── Button state ────────────────────────────────────────────────────────────
struct Buttons {
  bool left    = false;
  bool right   = false;
  bool forward = false;
  bool back    = false;
} btn;

// ─── Helpers ─────────────────────────────────────────────────────────────────
inline bool mapWall(int mx, int my) {
  if (mx < 0 || mx >= MAP_W || my < 0 || my >= MAP_H) return true;
  return (bool)pgm_read_byte(&worldMap[my][mx]);
}

// ─── DDA Raycaster ───────────────────────────────────────────────────────────
// Returns perpendicular wall distance for a single ray at `rayAngle`.
// Also sets `side`: 0 = hit a vertical wall face, 1 = horizontal.
float castRay(float px, float py, float rayAngle, int &side) {
  float rdx = cosf(rayAngle);
  float rdy = sinf(rayAngle);

  int mapX = (int)px;
  int mapY = (int)py;

  // Length of ray from one x/y-side to next
  float deltaX = (fabsf(rdx) < 1e-6f) ? 1e9f : fabsf(1.0f / rdx);
  float deltaY = (fabsf(rdy) < 1e-6f) ? 1e9f : fabsf(1.0f / rdy);

  float sideDistX, sideDistY;
  int stepX, stepY;

  if (rdx < 0) { stepX = -1; sideDistX = (px - mapX) * deltaX; }
  else          { stepX =  1; sideDistX = (mapX + 1.0f - px) * deltaX; }

  if (rdy < 0) { stepY = -1; sideDistY = (py - mapY) * deltaY; }
  else          { stepY =  1; sideDistY = (mapY + 1.0f - py) * deltaY; }

  // DDA march
  bool hit = false;
  for (int step = 0; step < 64 && !hit; step++) {
    if (sideDistX < sideDistY) {
      sideDistX += deltaX;
      mapX += stepX;
      side = 0;
    } else {
      sideDistY += deltaY;
      mapY += stepY;
      side = 1;
    }
    hit = mapWall(mapX, mapY);
  }

  // Perpendicular distance (avoids fish-eye)
  if (side == 0) return (mapX - px + (1 - stepX) / 2) / rdx;
  else           return (mapY - py + (1 - stepY) / 2) / rdy;
}

// ─── Render one frame ────────────────────────────────────────────────────────
void renderFrame() {
  display.clearDisplay();

  // Half FOV = ~30°
  const float FOV       = 0.52360f; // 30 degrees in radians
  const float rayStep   = (2.0f * FOV) / (float)(NUM_RAYS - 1);
  const float startAngle = player.angle - FOV;

  for (int col = 0; col < NUM_RAYS; col++) {
    float rayAngle = startAngle + col * rayStep;
    int side;
    float dist = castRay(player.x, player.y, rayAngle, side);
    if (dist < 0.001f) dist = 0.001f;

    // Wall stripe height
    int wallH = (int)(WALL_SCALE / dist);
    if (wallH > SCREEN_H) wallH = SCREEN_H;

    int top    = HALF_H - wallH / 2;
    int bottom = HALF_H + wallH / 2;

    // Draw ceiling (top half) – skip (leave black)
    // Draw wall stripe
    // Side walls are drawn lighter (dithered) for depth feel
    if (side == 0) {
      // Full-bright wall: solid line
      display.drawFastVLine(col, top, wallH, WHITE);
    } else {
      // Darker wall: draw every other pixel (simulate shade)
      for (int row = top; row < bottom; row++) {
        if ((row + col) & 1) display.drawPixel(col, row, WHITE);
      }
    }

    // Draw floor dots (simple scanline dots for atmosphere)
    for (int row = bottom + 1; row < SCREEN_H; row++) {
      if ((row * 3 + col) % 7 == 0) display.drawPixel(col, row, WHITE);
    }
  }

  // ── Minimap overlay (top-right corner) ──────────────────────────────────
  for (int my = 0; my < MAP_H; my++) {
    for (int mx = 0; mx < MAP_W; mx++) {
      int px2 = MINIMAP_X + mx * MINIMAP_SCALE;
      int py2 = MINIMAP_Y + my * MINIMAP_SCALE;
      if (mapWall(mx, my)) {
        display.fillRect(px2, py2, MINIMAP_SCALE - 1, MINIMAP_SCALE - 1, WHITE);
      }
    }
  }

  // Player dot on minimap
  int pdx = MINIMAP_X + (int)(player.x * MINIMAP_SCALE);
  int pdy = MINIMAP_Y + (int)(player.y * MINIMAP_SCALE);
  display.fillCircle(pdx, pdy, 1, WHITE);

  // Player direction line on minimap
  display.drawLine(pdx, pdy,
                   pdx + (int)(cosf(player.angle) * 3),
                   pdy + (int)(sinf(player.angle) * 3),
                   WHITE);

  display.display();
}

// ─── Input ───────────────────────────────────────────────────────────────────
void readButtons() {
  btn.left    = (digitalRead(BTN_LEFT)    == LOW);
  btn.right   = (digitalRead(BTN_RIGHT)   == LOW);

#ifdef BTN_FORWARD
  btn.forward = (digitalRead(BTN_FORWARD) == LOW);
#endif
#ifdef BTN_BACK
  btn.back    = (digitalRead(BTN_BACK)    == LOW);
#endif
}

void handleMovement() {
  // Rotate
  if (btn.left)  player.angle -= TURN_SPEED;
  if (btn.right) player.angle += TURN_SPEED;

  // Keep angle in [0, 2π)
  if (player.angle < 0)         player.angle += 2.0f * (float)M_PI;
  if (player.angle >= 2.0f * (float)M_PI) player.angle -= 2.0f * (float)M_PI;

  // Walk
  float dx = cosf(player.angle) * MOVE_SPEED;
  float dy = sinf(player.angle) * MOVE_SPEED;

  if (btn.forward) {
    float nx = player.x + dx;
    float ny = player.y + dy;
    if (!mapWall((int)nx, (int)player.y)) player.x = nx;
    if (!mapWall((int)player.x, (int)ny)) player.y = ny;
  }
  if (btn.back) {
    float nx = player.x - dx;
    float ny = player.y - dy;
    if (!mapWall((int)nx, (int)player.y)) player.x = nx;
    if (!mapWall((int)player.x, (int)ny)) player.y = ny;
  }
}

// ─── Splash screen ───────────────────────────────────────────────────────────
void splashScreen() {
  display.clearDisplay();

  // Title
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(10, 5);
  display.print("ESP32");
  display.setCursor(10, 22);
  display.print("DOOM");

  display.setTextSize(1);
  display.setCursor(4, 42);
  display.print("Raycaster Engine");
  display.setCursor(4, 52);
  display.print("< LEFT  RIGHT >");

  display.display();
  delay(2500);
}

// ─── Setup ───────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);

  // I²C
  Wire.begin(OLED_SDA, OLED_SCL);

  // Display init
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    Serial.println(F("SSD1306 init failed! Check wiring & I2C address."));
    for (;;);
  }
  display.setRotation(0);
  display.clearDisplay();
  display.display();

  // Buttons (active LOW with internal pull-up)
  pinMode(BTN_LEFT,    INPUT_PULLUP);
  pinMode(BTN_RIGHT,   INPUT_PULLUP);

#ifdef BTN_FORWARD
  pinMode(BTN_FORWARD, INPUT_PULLUP);
#endif
#ifdef BTN_BACK
  pinMode(BTN_BACK,    INPUT_PULLUP);
#endif

  splashScreen();
  Serial.println(F("ESP32 Doom Raycaster started."));
}

// ─── Main loop ───────────────────────────────────────────────────────────────
void loop() {
  static uint32_t lastFrame = 0;
  uint32_t now = millis();

  if (now - lastFrame >= FRAME_MS) {
    lastFrame = now;

    readButtons();
    handleMovement();
    renderFrame();

    // Debug output (comment out to save cycles)
    // Serial.printf("x=%.2f y=%.2f a=%.2f\n", player.x, player.y, player.angle);
  }
}
