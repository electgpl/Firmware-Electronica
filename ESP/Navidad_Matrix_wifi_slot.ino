/*
  Navidad_Matrix_v10.ino
  ------------------------------------------------------------
  3 x WS2812B-64 (8x8) concatenadas -> display logico 24 x 8 (192 LED)
  MCU: ESP32-S3 (Arduino-ESP32 core 3.x) + FastLED (>= 3.9)

  Efectos incluidos (14 + Juego Santa Runner):
    1. Fuegos artificiales (estallidos nitidos, baja persistencia, interactivo)
    2. Gran final: fuegos artificiales espectaculares (volcanes, salvas, minas y final)
    3. El Grinch robando regalos
    4. Expreso Polar (locomotora a vapor con dos vagones, humo y vias nevadas)
    5. Trineo cruzando el cielo
    6. Medias navideñas colgadas de la guirnalda
    7. Guirnalda de lamparitas
    8. Regalo sorpresa
    9. Texto (soporta mensajes en vivo desde Wi-Fi)
   10. Nieve nocturna acumulable
   11. Bastones de caramelo
   12. Persecucion (galletita de jengibre y muñecos de nieve)
   13. Papa Noel (HO HO HO)
   14. OVNI navideño
   15. JUEGO: Tragamonedas navideño (3 rodillos, frenado automatico, marco tipo Las Vegas; solo por Wi-Fi)
   16. JUEGO INTERACTIVO: Santa Runner (tipo Mario / Dino, 1 toque)

  Desde el celular: brillo y velocidad de los efectos (25..300 %, no afecta a los juegos).

  Wi-Fi Access Point: "Arbolito_Navidad"  (portal en http://4.3.2.1)
  Boton BOOT: pasa al efecto siguiente (y sale del modo juego).
*/

#include <FastLED.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <math.h>
#if __has_include(<esp_random.h>)
  #include <esp_random.h>
#else
  #include <esp_system.h>
#endif

// ===================== CONFIGURACION =====================
#define DATA_PIN    4
#define BUTTON_PIN  0

const char* AP_SSID = "Arbolito_Navidad";
// IP del AP fuera de los rangos privados: varios Android (Samsung entre ellos) no abren
// el portal cautivo cuando el AP esta en 192.168.x.x. Se entra con http://4.3.2.1
const IPAddress AP_IP(4, 3, 2, 1);

constexpr uint8_t  PANEL_W    = 8;
constexpr uint8_t  PANEL_H    = 8;
constexpr uint8_t  NUM_PANELS = 3;
constexpr uint8_t  MATRIX_W   = PANEL_W * NUM_PANELS;   // 24
constexpr uint8_t  MATRIX_H   = PANEL_H;                // 8
constexpr uint16_t NUM_LEDS   = (uint16_t)MATRIX_W * MATRIX_H;

constexpr bool SERPENTINE     = false;
constexpr bool REVERSE_PANELS = false;
constexpr bool FLIP_X         = false;
constexpr bool FLIP_Y         = false;

constexpr uint8_t  BRIGHTNESS         = 10;
constexpr uint32_t MAX_POWER_MA       = 2000;
constexpr uint16_t FPS                = 60;
constexpr uint32_t EFFECT_DURATION_MS = 15000;
constexpr float    TRANSITION_S       = 1.0f;
constexpr bool     MAPPING_TEST       = false;

const char* const MESSAGES[] = { "FELIZ NAVIDAD", "FELIZ 2027" };
constexpr uint8_t N_MESSAGES = sizeof(MESSAGES) / sizeof(MESSAGES[0]);
constexpr float   TEXT_SPEED = 15.0f;
// =========================================================

CRGB leds[NUM_LEDS + 1];
CRGB bufA[NUM_LEDS], bufB[NUM_LEDS];
CRGB* tgt = bufA;

WebServer server(80);
DNSServer dnsServer;

// Variables de control Wi-Fi e Interactividad
char liveMessage[64] = "";
volatile bool triggerLiveMsg = false;
volatile bool triggerFireworkJump = false;
volatile uint8_t manualFireworkReq = 0;
volatile bool gameJumpReq = false;
volatile int8_t forcedEffect = -1; // -1 = ciclo automatico
volatile bool slotSpinReq = false;  // tiron de palanca del tragamonedas
uint8_t globalBrightness = BRIGHTNESS;
float   brightBoost = 1.0f;             // refuerzo temporal de brillo (premio del tragamonedas)
float   speedMul = 1.0f;            // multiplicador de velocidad de los efectos (0,25..3,0)

// Indices fijos (se usan dentro de los efectos y en la interfaz web)
constexpr uint8_t IDX_FIREWORKS = 0;
constexpr uint8_t IDX_TEXT      = 8;
constexpr uint8_t IDX_SLOT      = 14;
constexpr uint8_t IDX_GAME      = 15;

// ---------------- Utilidades ----------------
static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float smooth01(float x) { x = clampf(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
static inline uint8_t u8f(float v) { return (uint8_t)clampf(v * 255.0f + 0.5f, 0.0f, 255.0f); }
static inline float frand(float a, float b) { return a + (b - a) * (random16() / 65535.0f); }
static inline int iround(float v) { return (int)floorf(v + 0.5f); }

uint16_t XY(uint8_t x, uint8_t y) {
  if (x >= MATRIX_W || y >= MATRIX_H) return NUM_LEDS;
  uint8_t panel = x / PANEL_W;
  uint8_t lx    = x % PANEL_W;
  if (REVERSE_PANELS) panel = NUM_PANELS - 1 - panel;
  if (FLIP_X) lx = PANEL_W - 1 - lx;
  if (FLIP_Y) y  = PANEL_H - 1 - y;
  if (SERPENTINE && (y & 1)) lx = PANEL_W - 1 - lx;
  return (uint16_t)panel * (PANEL_W * PANEL_H) + (uint16_t)y * PANEL_W + lx;
}

static inline bool inside(int x, int y) { return x >= 0 && y >= 0 && x < MATRIX_W && y < MATRIX_H; }
static inline CRGB& at(int x, int y) { return tgt[y * MATRIX_W + x]; }
static inline void px(int x, int y, const CRGB& c) { if (inside(x, y)) at(x, y) = c; }
static inline void pxMax(int x, int y, const CRGB& c) {
  if (!inside(x, y)) return;
  CRGB& d = at(x, y);
  if (c.r > d.r) d.r = c.r;
  if (c.g > d.g) d.g = c.g;
  if (c.b > d.b) d.b = c.b;
}
static inline void clearT() { fill_solid(tgt, NUM_LEDS, CRGB::Black); }
static inline CRGB scaled(CRGB c, float k) { c.nscale8(u8f(k)); return c; }

typedef CRGB (*ColorFn)(char);
void drawSprite(const char* const* rows, uint8_t nRows, int x0, int y0, ColorFn fn, bool mirror = false) {
  for (uint8_t r = 0; r < nRows; r++) {
    const char* s = rows[r];
    int w = (int)strlen(s);
    for (int c = 0; c < w; c++) {
      char ch = mirror ? s[w - 1 - c] : s[c];
      if (ch == '.') continue;
      px(x0 + c, y0 + r, fn(ch));
    }
  }
}

// ---------------- Font 5x7 ----------------
static const char FONT_CHARS[] = " !*-.0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const uint8_t FONT[][5] = {
  {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x14,0x08,0x3E,0x08,0x14},
  {0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
  {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
  {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
  {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
  {0x06,0x49,0x49,0x29,0x1E},
  {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
  {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
  {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
  {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
  {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
  {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
  {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
  {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},
};

const uint8_t* glyph(char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  if (c == '\0') return FONT[0];
  const char* p = strchr(FONT_CHARS, c);
  return p ? FONT[p - FONT_CHARS] : FONT[0];
}

// ---------------- Paletas ----------------
DEFINE_GRADIENT_PALETTE(gp_text) {
    0, 255,   0,   0,
   64, 255, 130,   0,
  128,   0, 210,  30,
  192, 255, 130,   0,
  255, 255,   0,   0 };

// =========================================================
//                        EFECTOS (1 - 15)
// =========================================================

// ---------- 1. Fuegos artificiales (Nitidos y de baja persistencia) ----------
enum SparkKind : uint8_t { K_NORMAL, K_WILLOW, K_COMET, K_STROBE, K_TRAIL };
struct Spark {
  float x, y, vx, vy, life, maxLife, drag, g;
  CRGB c, c2;
  SparkKind kind;
  int8_t lx, ly, t1x, t1y, t2x, t2y;
  bool alive;
};
constexpr int NSPARK = 480;   // ampliado para el Gran final
static Spark sparks[NSPARK];

static void spawnSpark(float x, float y, float vx, float vy, float life, float drag, float g,
                       const CRGB& c, const CRGB& c2, uint8_t k) {
  for (auto& p : sparks) if (!p.alive) {
    p.x = x; p.y = y; p.vx = vx; p.vy = vy;
    p.life = 0; p.maxLife = life; p.drag = drag; p.g = g;
    p.c = c; p.c2 = c2; p.kind = (SparkKind)k;
    p.lx = p.ly = p.t1x = p.t1y = p.t2x = p.t2y = -1;
    p.alive = true;
    return;
  }
}

static inline void radial(float vmax, float vminFrac, float& vx, float& vy) {
  float a = frand(0.0f, 2.0f * PI);
  float v = vmax * frand(vminFrac, 1.0f);
  vx = cosf(a) * v;
  vy = sinf(a) * v - 0.5f;
}

struct Pop { int8_t x, y; float life; };
static Pop pops[4];

static void burstAt(float cx, float cy, const CRGB& rc, const CRGB& c2) {
  float vx, vy;
  for (auto& pp : pops) if (pp.life <= 0) { pp.x = iround(cx); pp.y = iround(cy); pp.life = 0.035f; break; }
  switch (random8(5)) {
    case 0:   // peonia nitida (34 chispas rapidas)
      for (int i = 0; i < 34; i++) {
        radial(frand(13.0f, 18.0f), 0.35f, vx, vy);
        CRGB c = (random8() < 35) ? CRGB(255, 255, 255) : rc;
        spawnSpark(cx, cy, vx, vy, frand(0.45f, 0.72f), 1.4f, 11.0f, c, c, K_NORMAL);
      }
      break;
    case 1:   // sauce dorado breve
      for (int i = 0; i < 30; i++) {
        radial(frand(11.0f, 15.0f), 0.4f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.65f, 0.95f), 1.5f, 14.0f, CRGB(255, 150, 30), CRGB(140, 40, 0), K_WILLOW);
      }
      break;
    case 2:   // cambio de color
      for (int i = 0; i < 34; i++) {
        radial(frand(13.0f, 18.0f), 0.35f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.48f, 0.75f), 1.4f, 11.0f, rc, c2, K_NORMAL);
      }
      break;
    case 3: { // crossette (6 puntas que abren en 4 chispas)
      float off = frand(0.0f, 2.0f * PI);
      for (int i = 0; i < 6; i++) {
        float a = off + i * 2.0f * PI / 6.0f, v = frand(12.0f, 15.0f);
        spawnSpark(cx, cy, cosf(a) * v, sinf(a) * v, 0.24f, 1.2f, 6.0f, rc, rc, K_COMET);
      }
      break;
    }
    default:  // estroboscopico breve
      for (int i = 0; i < 32; i++) {
        radial(frand(12.0f, 16.0f), 0.35f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.50f, 0.75f), 1.4f, 11.0f, CRGB(255, 200, 90), CRGB(255, 255, 255), K_STROBE);
      }
      break;
  }
}

// Actualiza y dibuja todas las chispas y destellos (compartido por los dos efectos de fuegos)
static void updateDrawSparks(float dt) {
  for (auto& p : sparks) {
    if (!p.alive) continue;
    p.life += dt;
    if (p.life >= p.maxLife || p.y > 8.5f) {
      p.alive = false;
      if (p.kind == K_COMET && p.life >= p.maxLife) {
        float px0 = p.x, py0 = p.y; CRGB c = p.c;
        for (int k = 0; k < 4; k++) {
          float a = frand(0.0f, 2.0f * PI), v = frand(6.0f, 9.0f);
          spawnSpark(px0, py0, cosf(a) * v, sinf(a) * v, frand(0.32f, 0.48f), 1.5f, 9.0f, c, c, K_NORMAL);
        }
      }
      continue;
    }
    float dk = expf(-p.drag * dt);
    p.vx *= dk; p.vy *= dk;
    p.vy += p.g * dt;
    p.x  += p.vx * dt;
    p.y  += p.vy * dt;

    float a = p.life / p.maxLife, k;
    CRGB c;
    switch (p.kind) {
      case K_TRAIL:
        k = 1.0f - a; c = p.c;
        break;
      case K_WILLOW:
        k = powf(1.0f - a, 1.4f);
        c = blend(p.c, p.c2, u8f(a));
        break;
      case K_COMET:
        k = 1.0f; c = p.c;
        break;
      case K_STROBE:
        k = (random8() < 110) ? (1.0f - a) : 0.0f;
        c = (random8() < 128) ? p.c2 : p.c;
        break;
      default:
        k = powf(1.0f - a, 1.5f); // caida de brillo rapida al final
        c = (a < 0.45f) ? p.c : p.c2;
        break;
    }
    if (p.life < 0.03f && p.kind != K_TRAIL) c = CRGB(255, 255, 255);

    int xi = iround(p.x), yi = iround(p.y);
    if (xi != p.lx || yi != p.ly) { p.t2x = p.t1x; p.t2y = p.t1y; p.t1x = p.lx; p.t1y = p.ly; p.lx = xi; p.ly = yi; }
    if (p.t1x >= 0) pxMax(p.t1x, p.t1y, scaled(c, k * 0.25f));
    pxMax(xi, yi, scaled(c, k));
  }

  for (auto& pp : pops) { // destello central breve (cruz de 5 px, ~35 ms)
    if (pp.life <= 0) continue;
    pp.life -= dt;
    CRGB w(255, 255, 255);
    pxMax(pp.x, pp.y, w);
    pxMax(pp.x - 1, pp.y, w); pxMax(pp.x + 1, pp.y, w);
    pxMax(pp.x, pp.y - 1, w); pxMax(pp.x, pp.y + 1, w);
  }
}

void fxFireworks(bool init, float t, float dt) {
  struct Rocket { int8_t x; float y, vy; CRGB c; bool alive; };
  static Rocket rk[3];
  static float nextLaunch;
  static const CRGB pal[7] = { CRGB(255, 20, 0), CRGB(0, 255, 40), CRGB(30, 80, 255), CRGB(255, 0, 150),
                               CRGB(255, 150, 0), CRGB(170, 0, 255), CRGB(0, 210, 210) };
  constexpr float G_ROCKET = 19.0f;

  if (init) {
    for (auto& p : sparks) p.alive = false;
    for (auto& q : rk) q.alive = false;
    for (auto& pp : pops) pp.life = 0;
    nextLaunch = 0.2f;
  }

  clearT();

  nextLaunch -= dt;
  bool launchNow = (nextLaunch <= 0);
  if (manualFireworkReq > 0) {
    manualFireworkReq--;
    launchNow = true;
  }

  if (launchNow) {
    if (nextLaunch <= 0) nextLaunch = frand(0.75f, 1.35f);
    for (auto& q : rk) if (!q.alive) {
      q.alive = true;
      q.x  = 3 + random8(MATRIX_W - 6);
      q.y  = 7.5f;
      q.vy = -sqrtf(2.0f * G_ROCKET * frand(4.6f, 5.8f));
      q.c  = pal[random8(7)];
      break;
    }
  }

  for (auto& q : rk) {
    if (!q.alive) continue;
    q.vy += G_ROCKET * dt;
    q.y  += q.vy * dt;
    if (random8() < 160)
      spawnSpark(q.x + frand(-0.2f, 0.2f), q.y + 0.5f, frand(-0.8f, 0.8f), frand(1.5f, 3.5f),
                 frand(0.14f, 0.28f), 1.5f, 6.0f, CRGB(255, 150, 40), CRGB(255, 150, 40), K_TRAIL);
    uint8_t fl = 200 + random8(56);
    pxMax(q.x, iround(q.y), CRGB(fl, (uint8_t)(fl * 0.85f), (uint8_t)(fl * 0.6f)));
    if (q.vy > -1.0f) { burstAt(q.x, q.y, q.c, pal[random8(7)]); q.alive = false; }
  }

  updateDrawSparks(dt);
}

// ---------- 2. Gran final (fuegos artificiales espectaculares) ----------
// Ciclo de 12 s que va creciendo, como el cierre de un show:
//   0..4 s    apertura: volcanes en el suelo + salvas de 2 cohetes cada 0,5..0,8 s
//   4..9 s    cuerpo:   salvas de 3-4 cohetes cada 0,28..0,5 s + "minas" desde el suelo
//   9..10,5 s final:    volcanes + cohetes de a pares cada 0,15 s
//   10,5..12  calma:    se apagan las ultimas chispas y vuelve a empezar
// Comparte el pool de chispas y el render de fxFireworks (updateDrawSparks).
static void finaleBurst(float cx, float cy, const CRGB& rc, const CRGB& c2) {
  float vx, vy;
  for (auto& pp : pops) if (pp.life <= 0) { pp.x = iround(cx); pp.y = iround(cy); pp.life = 0.05f; break; }
  switch (random8(6)) {
    case 0: case 1:   // peonia grande
      for (int i = 0; i < 60; i++) {
        radial(frand(15.0f, 20.0f), 0.3f, vx, vy);
        CRGB c = (random8() < 40) ? CRGB(255, 255, 255) : rc;
        spawnSpark(cx, cy, vx, vy, frand(0.55f, 0.9f), 1.4f, 10.0f, c, c, K_NORMAL);
      }
      break;
    case 2:           // peonia con nucleo de otro color
      for (int i = 0; i < 45; i++) {
        radial(frand(16.0f, 20.0f), 0.45f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.6f, 0.9f), 1.4f, 10.0f, rc, rc, K_NORMAL);
      }
      for (int i = 0; i < 20; i++) {
        radial(frand(6.0f, 9.0f), 0.2f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.6f, 0.9f), 1.4f, 10.0f, c2, c2, K_NORMAL);
      }
      break;
    case 3:           // sauce dorado
      for (int i = 0; i < 50; i++) {
        radial(frand(12.0f, 16.0f), 0.4f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.9f, 1.3f), 1.6f, 13.0f, CRGB(255, 150, 30), CRGB(140, 40, 0), K_WILLOW);
      }
      break;
    case 4: {         // crossette de 8 puntas
      float off = frand(0.0f, 2.0f * PI);
      for (int i = 0; i < 8; i++) {
        float a = off + i * 2.0f * PI / 8.0f, v = frand(13.0f, 16.0f);
        spawnSpark(cx, cy, cosf(a) * v, sinf(a) * v, 0.26f, 1.2f, 6.0f, rc, rc, K_COMET);
      }
      break;
    }
    default:          // estroboscopico
      for (int i = 0; i < 55; i++) {
        radial(frand(14.0f, 18.0f), 0.3f, vx, vy);
        spawnSpark(cx, cy, vx, vy, frand(0.6f, 0.9f), 1.4f, 10.0f, CRGB(255, 200, 90), CRGB(255, 255, 255), K_STROBE);
      }
      break;
  }
}

// "Mina": abanico de chispas que sale del suelo hacia arriba
static void finaleMine(float x, const CRGB& c) {
  for (auto& pp : pops) if (pp.life <= 0) { pp.x = iround(x); pp.y = 7; pp.life = 0.05f; break; }
  for (int i = 0; i < 30; i++) {
    float a = -PI / 2 + frand(-0.55f, 0.55f), v = frand(12.0f, 18.0f);
    spawnSpark(x, 7.5f, cosf(a) * v, sinf(a) * v, frand(0.5f, 0.8f), 1.3f, 12.0f, c, c, K_NORMAL);
  }
}

void fxFinale(bool init, float t, float dt) {
  struct Rocket { int8_t x; float y, vy; CRGB c; bool alive; };
  static Rocket rk[10];
  static float cyc, nextSalvo;
  static const CRGB pal[7] = { CRGB(255, 20, 0), CRGB(0, 255, 40), CRGB(30, 80, 255), CRGB(255, 0, 150),
                               CRGB(255, 150, 0), CRGB(170, 0, 255), CRGB(0, 210, 210) };
  static const int8_t fountainX[3] = { 4, 12, 19 };
  constexpr float G_ROCKET = 24.0f, CYCLE = 12.0f;

  auto launch = [](int x) {
    for (auto& q : rk) if (!q.alive) {
      q.alive = true;
      q.x  = (int8_t)constrain(x, 2, MATRIX_W - 3);
      q.y  = 7.5f;
      q.vy = -sqrtf(2.0f * 24.0f * frand(4.5f, 6.0f));     // ascenso ~0,6 s
      q.c  = pal[random8(7)];
      return;
    }
  };

  if (init) {
    for (auto& p : sparks) p.alive = false;
    for (auto& q : rk) q.alive = false;
    for (auto& pp : pops) pp.life = 0;
    cyc = 0; nextSalvo = 0.2f;
  }

  cyc += dt;
  if (cyc >= CYCLE) cyc = 0;
  clearT();

  // volcanes en el suelo
  if (cyc < 4.0f || (cyc > 9.0f && cyc < 10.5f))
    for (uint8_t f = 0; f < 3; f++)
      for (uint8_t k = 0; k < 2; k++)
        if (random8() < 170)
          spawnSpark(fountainX[f] + frand(-0.3f, 0.3f), 7.5f, frand(-2.5f, 2.5f), -frand(9.0f, 14.0f),
                     frand(0.35f, 0.6f), 1.2f, 16.0f, CRGB(255, 170, 50), CRGB(255, 170, 50), K_TRAIL);

  // salvas
  nextSalvo -= dt;
  if (nextSalvo <= 0) {
    if (cyc < 4.0f) {
      nextSalvo = frand(0.5f, 0.8f);
      launch(2 + random8(10));
      launch(12 + random8(10));
    } else if (cyc < 9.0f) {
      nextSalvo = frand(0.28f, 0.5f);
      uint8_t n = 3 + random8(2);
      for (uint8_t i = 0; i < n; i++) launch(2 + random8(MATRIX_W - 4));
      if (random8() < 70) finaleMine(frand(3.0f, MATRIX_W - 4.0f), pal[random8(7)]);
    } else if (cyc < 10.5f) {
      nextSalvo = 0.15f;
      launch(2 + random8(10));
      launch(12 + random8(10));
    } else {
      nextSalvo = 0.1f;                                    // calma
    }
  }

  for (auto& q : rk) {
    if (!q.alive) continue;
    q.vy += G_ROCKET * dt;
    q.y  += q.vy * dt;
    if (random8() < 160)
      spawnSpark(q.x + frand(-0.2f, 0.2f), q.y + 0.5f, frand(-0.8f, 0.8f), frand(1.5f, 3.5f),
                 frand(0.14f, 0.28f), 1.5f, 6.0f, CRGB(255, 150, 40), CRGB(255, 150, 40), K_TRAIL);
    uint8_t fl = 200 + random8(56);
    pxMax(q.x, iround(q.y), CRGB(fl, (uint8_t)(fl * 0.85f), (uint8_t)(fl * 0.6f)));
    if (q.vy > -1.0f) { finaleBurst(q.x, q.y, q.c, pal[random8(7)]); q.alive = false; }
  }

  updateDrawSparks(dt);
}

// ---------- 3. El Grinch ----------
static const char* const TREE_SPR[8] = {
  "...Y...",
  "..GGG..",
  ".GGRGG.",
  ".GGGGG.",
  "GGBGGGB",
  "GGGGGGG",
  "...T...",
  "..TTT..",
};
static const char* const GRINCH_SPR[7] = {
  ".GGGG.",
  "GYGGYG",
  ".GGGG.",
  ".GGGG.",
  "GGGGGG",
  ".G..G.",
  "G....G",
};

CRGB grinchColor(char ch) {
  switch (ch) {
    case 'G': return CRGB(40, 230, 0);
    case 'Y': return CRGB(255, 220, 0);
    case 'R': return CRGB(230, 0, 0);
    case 'B': return CRGB(0, 120, 255);
    case 'T': return CRGB(120, 60, 15);
    default:  return CRGB::Black;
  }
}

void fxGrinch(bool init, float t, float dt) {
  static float c;
  if (init) c = 0;
  c += dt;
  if (c > 7.5f) c = 0;

  clearT();

  drawSprite(TREE_SPR, 8, 16, 0, grinchColor);
  if (((int)(t * 5.0f)) & 1) {
    px(18, 3, CRGB(255, 180, 0));
    px(20, 5, CRGB(255, 0, 160));
  }

  bool giftsPresent = (c < 3.4f);
  if (giftsPresent) {
    px(13, 6, CRGB(220, 0, 0)); px(14, 6, CRGB(255, 180, 0));
    px(13, 7, CRGB(220, 0, 0)); px(14, 7, CRGB(255, 180, 0));
    px(22, 6, CRGB(0, 80, 255)); px(23, 6, CRGB(220, 220, 220));
    px(22, 7, CRGB(0, 80, 255)); px(23, 7, CRGB(220, 220, 220));
  }

  float gx = -7.0f;
  int gy = 1;
  bool mirror = false;
  int bagSize = 0;

  if (c < 2.2f) {
    gx = -6.0f + 14.0f * smooth01(c / 2.2f);
    gy = (((int)(t * 6.0f)) & 1) ? 1 : 2;
    bagSize = 1;
  } else if (c < 3.6f) {
    gx = 8.0f;
    gy = (c > 2.8f && c < 3.1f) ? 0 : 1;
    bagSize = (c < 2.9f) ? 1 : 2;
  } else if (c < 6.0f) {
    mirror = true;
    gx = 8.0f - (c - 3.6f) * 9.5f;
    gy = (((int)(t * 14.0f)) & 1) ? 0 : 1;
    bagSize = 2;
  } else {
    gx = -20.0f;
  }

  int gxi = iround(gx);
  if (gxi > -12 && gxi < MATRIX_W) {
    drawSprite(GRINCH_SPR, 7, gxi, gy, grinchColor, mirror);
    int bx = mirror ? (gxi + 6) : (gxi - 3);
    if (bagSize == 1) {
      for (int y = 3; y <= 6; y++)
        for (int x = bx; x < bx + 3; x++) px(x, y, CRGB(190, 0, 0));
    } else if (bagSize == 2) {
      for (int y = 1; y <= 6; y++)
        for (int x = bx - 1; x < bx + 4; x++) px(x, y, CRGB(210, 0, 0));
      px(bx + 1, 1, CRGB(255, 190, 0));
      px(bx + 2, 1, CRGB(0, 220, 40));
    }
  }
}

// ---------- 4. Expreso Polar ----------
// Va hacia la derecha: vagon verde + vagon rojo + locomotora adelante (23 x 6).
// Locomotora: cabina roja con ventana, caldera verde, chimenea, farol y quitapiedras.
// Vagones de pasajeros con ventanas encendidas y techo nevado.
static const char* const TRAIN[6] = {
  "..............RRR..KK..",
  "WWWWWW.WWWWWW.RYR..KK..",
  "GYGGYG.RYRRYR.RRRBBBBB.",
  "GGGGGG.RRRRRR.RRRBBBBBL",
  "ggggggkggggggkggggggggg",
  ".O..O...O..O...OO..OO.V",
};
constexpr int TRAIN_W = 23;

CRGB trainColor(char ch) {
  switch (ch) {
    case 'K': return CRGB(70, 70, 85);      // chimenea
    case 'R': return CRGB(190, 0, 0);       // cabina / vagon rojo
    case 'G': return CRGB(0, 150, 40);      // vagon verde
    case 'B': return CRGB(0, 90, 30);       // caldera
    case 'Y': return CRGB(255, 210, 60);    // ventanas
    case 'W': return CRGB(200, 205, 215);   // techo nevado
    case 'g': return CRGB(200, 140, 0);     // chasis dorado
    case 'k': return CRGB(100, 100, 110);   // enganche
    case 'L': return CRGB(255, 240, 180);   // farol
    case 'V': return CRGB(150, 150, 160);   // quitapiedras
    case 'O': return CRGB(160, 160, 175);   // ruedas
    default:  return CRGB::Black;
  }
}

void fxPolarExpress(bool init, float t, float dt) {
  struct Smoke { float x, y, vx, vy, life, maxLife; bool alive; };
  constexpr int NSMOKE = 35;
  static Smoke sm[NSMOKE];
  static float tx, emit;

  if (init) { tx = -TRAIN_W - 1.0f; emit = 0; for (auto& s : sm) s.alive = false; }

  tx += 6.5f * dt;
  if (tx > MATRIX_W + 2) tx = -TRAIN_W - 1.0f;

  clearT();

  for (uint8_t x = 0; x < MATRIX_W; x++) {
    px(x, 7, (x & 1) ? CRGB(140, 150, 170) : CRGB(60, 70, 90));
  }

  int frontX = iround(tx) + TRAIN_W;                 // haz del farol delante de la locomotora
  for (int d = 0; d < 5; d++) {
    pxMax(frontX + d, 4, scaled(CRGB(255, 230, 140), 1.0f - d * 0.2f));
    pxMax(frontX + d, 5, scaled(CRGB(255, 230, 140), 0.6f - d * 0.12f));
  }

  emit += dt;
  if (emit > 0.06f) {
    emit = 0;
    for (auto& s : sm) if (!s.alive) {
      s.alive = true;
      s.x = tx + 19.5f;                            // boca de la chimenea
      s.y = 0.4f;
      s.vx = frand(-3.0f, -1.0f);                  // el humo queda atras y casi horizontal
      s.vy = frand(-0.6f, 0.2f);
      s.life = 0;
      s.maxLife = frand(0.8f, 1.5f);
      break;
    }
  }
  for (auto& s : sm) {
    if (!s.alive) continue;
    s.life += dt;
    if (s.life >= s.maxLife) { s.alive = false; continue; }
    s.x += s.vx * dt;
    s.y += s.vy * dt;
    float k = 1.0f - (s.life / s.maxLife);
    pxMax(iround(s.x), iround(s.y), scaled(CRGB(180, 190, 210), k * 0.7f));
  }

  drawSprite(TRAIN, 6, iround(tx), 1, trainColor);
}

// ---------- 5. Trineo ----------
static const char* const SLEIGH[5] = {
  ".wrr........a.a...a.a",
  "..ws.........bb....bb",
  "r.rrr.rkkbbbbbkbbbbb.",
  "rrrrrrr..bbbb..bbbb..",
  "ggggggg..b..b..b..b..",
};
static const char* const SLEIGH_LEGS_B = "ggggggg...b..b..b..b.";

CRGB sleighColor(char ch) {
  switch (ch) {
    case 'w': return CRGB(190, 190, 190);
    case 'r': return CRGB(210, 0, 0);
    case 's': return CRGB(170, 95, 55);
    case 'k': return CRGB(110, 55, 10);
    case 'b': return CRGB(110, 50, 10);
    case 'a': return CRGB(160, 110, 40);
    case 'g': return CRGB(255, 170, 0);
    default:  return CRGB::Black;
  }
}

void fxSleigh(bool init, float t, float dt) {
  struct P { int8_t x; float y; float life, maxLife; bool alive; };
  constexpr int NP = 40;
  static P p[NP];
  static float sx, wait, emit;
  constexpr int SPRITE_W = 21;

  if (init) { sx = -SPRITE_W; wait = 0; emit = 0; for (auto& q : p) q.alive = false; }

  clearT();

  if (wait > 0) wait -= dt;
  else {
    sx += 7.0f * dt;
    if (sx > MATRIX_W + 1) { sx = -SPRITE_W; wait = 1.2f; }
  }
  int x0 = (int)floorf(sx);
  int y0 = (sinf(t * 2.5f) > 0) ? 1 : 2;

  emit += dt;
  if (wait <= 0 && emit > 0.05f) {
    emit = 0;
    for (auto& q : p) if (!q.alive) {
      q.alive = true; q.x = x0 - 1; q.y = y0 + 3 + random8(2);
      q.life = 0; q.maxLife = frand(0.35f, 0.8f);
      break;
    }
  }
  for (auto& q : p) {
    if (!q.alive) continue;
    q.life += dt;
    q.y += 2.0f * dt;
    if (q.life >= q.maxLife || q.y > 7.5f) { q.alive = false; continue; }
    pxMax(q.x, iround(q.y), scaled(CRGB(255, 160, 30), 1.0f - q.life / q.maxLife));
  }

  const char* rows[5] = { SLEIGH[0], SLEIGH[1], SLEIGH[2], SLEIGH[3],
                          (((int)(t * 8.0f)) & 1) ? SLEIGH_LEGS_B : SLEIGH[4] };
  drawSprite(rows, 5, x0, y0, sleighColor);
}

// ---------- 6. Medias navideñas ----------
// Una media por panel colgada de una guirnalda con lucecitas (fila 0).
// Puño blanco, cuerpo de color y la parte de abajo (pie) que se balancea 1 px.
static const char* const STOCKING[7] = {
  "WWWW..",
  "WWWW..",
  "BBBB..",
  "BBBB..",
  "BBBBBB",
  "BBBBBB",
  ".BBBB.",
};
static uint8_t gStockStyle = 0, gStockRow = 0;

CRGB stockingColor(char ch) {
  if (ch == 'W') return CRGB(220, 220, 225);
  switch (gStockStyle) {
    case 0:  return CRGB(220, 0, 0);                                            // roja
    case 1:  return CRGB(0, 190, 30);                                           // verde
    default: return (gStockRow & 1) ? CRGB(220, 220, 225) : CRGB(220, 0, 0);    // rayada
  }
}

void fxStockings(bool init, float t, float dt) {
  static const CRGB lights[4] = { CRGB(255, 0, 0), CRGB(255, 160, 0), CRGB(0, 80, 255), CRGB(255, 0, 150) };
  clearT();

  // guirnalda del estante con lucecitas que van cambiando
  int st = (int)(t * 4.0f);
  for (uint8_t x = 0; x < MATRIX_W; x++)
    px(x, 0, (x % 3 == 1) ? lights[(x / 3 + st) % 4] : CRGB(0, 70, 10));

  for (uint8_t p = 0; p < NUM_PANELS; p++) {
    gStockStyle = p;
    int swing = (sinf(t * 2.6f + p * 1.9f) > 0.35f) ? 1 : 0;   // el pie se balancea
    int x0 = p * PANEL_W + 1;
    for (uint8_t r = 0; r < 7; r++) {
      gStockRow = r;
      const char* line = STOCKING[r];
      int dx = (r >= 4) ? swing : 0;
      for (uint8_t c = 0; line[c]; c++) {
        if (line[c] == '.') continue;
        px(x0 + c + dx, 1 + r, stockingColor(line[c]));
      }
    }
    if (fmodf(t + p * 0.9f, 2.7f) < 0.12f) px(x0 + 1 + (p % 3), 1, CRGB(255, 255, 255));   // destello en el puño
  }
}

// ---------- 7. Guirnalda de lamparitas ----------
void fxStringLights(bool init, float t, float dt) {
  struct B { int8_t x, y; };
  constexpr uint8_t MAXB = 2 * MATRIX_W;
  static B b[MAXB];
  static uint8_t nB, wireY[2][MATRIX_W], rnd[MAXB];
  static float acc, modeT;
  static uint16_t step;
  static uint8_t mode;
  static const CRGB pal[5] = { CRGB(255, 0, 0), CRGB(0, 255, 0), CRGB(0, 70, 255),
                               CRGB(255, 150, 0), CRGB(255, 0, 160) };

  if (init) {
    nB = 0;
    for (uint8_t x = 0; x < MATRIX_W; x++) {
      float u1 = ((x % 8) - 3.5f) / 3.5f;
      float u2 = (((x + 4) % 8) - 3.5f) / 3.5f;
      wireY[0][x] = iround(0.3f + 2.2f * (1.0f - u1 * u1));
      wireY[1][x] = iround(4.0f + 2.0f * (1.0f - u2 * u2));
    }
    for (uint8_t x = 0; x < MATRIX_W; x++)  b[nB++] = { (int8_t)x, (int8_t)(wireY[0][x] + 1) };
    for (int x = MATRIX_W - 1; x >= 0; x--) b[nB++] = { (int8_t)x, (int8_t)(wireY[1][x] + 1) };
    acc = 0; modeT = 0; step = 0; mode = 0;
  }

  acc += dt;
  while (acc >= 0.06f) { acc -= 0.06f; step++; for (uint8_t i = 0; i < nB; i++) rnd[i] = random8(); }
  modeT += dt;
  if (modeT > 2.2f) { modeT = 0; mode = (mode + 1) % 8; }

  clearT();
  for (uint8_t x = 0; x < MATRIX_W; x++) { px(x, wireY[0][x], CRGB(0, 30, 0)); px(x, wireY[1][x], CRGB(0, 30, 0)); }

  for (uint8_t i = 0; i < nB; i++) {
    CRGB c = CRGB::Black;
    switch (mode) {
      case 0: if ((i + step) % 3 == 0) c = pal[(i / 3) % 5]; break;
      case 1: c = ((i + step / 4) & 1) ? pal[0] : pal[1]; break;
      case 2: c = pal[((i + step) / 2) % 5]; break;
      case 3: if (rnd[i] < 150) c = pal[rnd[i] % 5]; break;
      case 4: { uint16_t w = step % (2 * nB);
                if ((w < nB) ? (i <= w) : (i > w - nB)) c = pal[(i / 2) % 5]; } break;
      case 5: if (((i + step) % 8) < 3 || ((i + 2 * nB - step) % 8) < 3) c = pal[(step / 8) % 5]; break;
      case 6: c = (step & 2) ? pal[(step / 4) % 5] : CRGB::Black; break;
      default: c = (rnd[i] < 40) ? CRGB(255, 255, 255) : pal[i % 5]; break;
    }
    if (c) px(b[i].x, b[i].y, c);
  }
}

// ---------- 8. Regalo sorpresa ----------
void fxGift(bool init, float t, float dt) {
  struct P { float x, y, vx, vy, life, maxLife; CRGB c; bool alive; };
  constexpr int NP = 160;
  static P p[NP];
  static float ph, lidY, lidVy, oy, vy;
  static uint8_t stage, scheme;
  static int8_t bx0, popT10;
  struct Sch { CRGB box, lid, rib; };
  static const Sch S[4] = {
    { CRGB(220, 0, 0),  CRGB(130, 0, 0),  CRGB(255, 170, 0) },
    { CRGB(0, 60, 230), CRGB(0, 25, 130), CRGB(200, 200, 200) },
    { CRGB(0, 190, 30), CRGB(0, 95, 15),  CRGB(255, 170, 0) },
    { CRGB(200, 0, 150), CRGB(110, 0, 80), CRGB(255, 255, 255) },
  };
  static const CRGB conf[6] = { CRGB(255, 0, 0), CRGB(255, 170, 0), CRGB(0, 255, 40),
                                CRGB(30, 90, 255), CRGB(255, 0, 160), CRGB(255, 255, 255) };
  constexpr int BW = 10;

  auto newBox = []() {
    bx0 = 1 + random8(MATRIX_W - BW - 1);
    oy = -9.0f; vy = 0; ph = 0; stage = 0;
  };

  if (init) { scheme = 0; newBox(); for (auto& q : p) q.alive = false; popT10 = 0; }

  ph += dt;
  int shake = 0, lidHop = 0;

  if (stage == 0) {
    vy += 70.0f * dt; oy += vy * dt;
    if (oy >= 0) {
      oy = 0;
      if (vy < 6.0f) { stage = 1; ph = 0; vy = 0; }
      else vy = -vy * 0.35f;
    }
  } else if (stage == 1) {
    int f = (int)(ph * 20.0f);
    shake  = (f & 1) ? 1 : -1;
    lidHop = (f % 2 == 0) ? -1 : 0;
    if (ph > 0.6f) {
      stage = 2; ph = 0; lidY = 0; lidVy = -22.0f; popT10 = 6;
      int cx = bx0 + BW / 2;
      for (auto& q : p) {
        float a = frand(-PI * 0.9f, -PI * 0.1f), v = frand(12.0f, 24.0f);
        q.x = frand(cx - 3.5f, cx + 2.5f); q.y = 3.0f;
        q.vx = cosf(a) * v; q.vy = sinf(a) * v;
        q.life = 0; q.maxLife = frand(1.0f, 2.0f);
        q.c = conf[random8(6)];
        q.alive = true;
      }
    }
  } else if (stage == 2) {
    lidVy += 20.0f * dt; lidY += lidVy * dt;
    if (ph > 1.9f) { stage = 3; ph = 0; }
  } else if (stage == 3 && ph > 0.25f) {
    scheme = (scheme + 1) % 4;
    newBox();
  }

  const Sch& sc = S[scheme];
  int bx = bx0 + shake, by = iround(oy);
  clearT();

  if (stage == 2 && ph < 0.8f) {
    float k = 1.0f - ph / 0.8f;
    for (int x = bx0 + 1; x < bx0 + BW - 1; x++)
      for (int y = 0; y < 3; y++)
        if (random8() < 140) pxMax(x, y, scaled(CRGB(255, 200, 80), k * (0.35f + 0.3f * y)));
  }

  int rib0 = bx0 + BW / 2 - 1;
  for (int y = 3; y < 8; y++)
    for (int x = 0; x < BW; x++) {
      int gx = bx0 + x;
      px(bx + x, y + by, (gx == rib0 || gx == rib0 + 1 || y == 5) ? sc.rib : sc.box);
    }

  int ly = (stage >= 2) ? iround(lidY) : (lidHop + by);
  if (2 + ly >= -2) {
    for (int x = -1; x <= BW; x++) {
      int gx = bx0 + x;
      px(bx + x, 2 + ly, (gx == rib0 || gx == rib0 + 1) ? sc.rib : sc.lid);
    }
    int r = rib0 + shake;
    px(r - 1, 1 + ly, sc.rib); px(r, 1 + ly, sc.rib); px(r + 1, 1 + ly, sc.rib); px(r + 2, 1 + ly, sc.rib);
    px(r - 2, ly, sc.rib); px(r - 1, ly, sc.rib); px(r + 2, ly, sc.rib); px(r + 3, ly, sc.rib);
  }

  if (popT10 > 0) {
    popT10--;
    for (int x = bx0 + 1; x < bx0 + BW - 1; x++) pxMax(x, 2, CRGB(255, 255, 255));
  }

  for (auto& q : p) {
    if (!q.alive) continue;
    q.life += dt;
    if (q.life >= q.maxLife || q.y > 8.0f) { q.alive = false; continue; }
    float dk = expf(-2.0f * dt);
    q.vx *= dk; q.vy *= dk; q.vy += 12.0f * dt;
    q.x += q.vx * dt; q.y += q.vy * dt;
    float k = (q.life > q.maxLife - 0.3f) ? (q.maxLife - q.life) / 0.3f : 1.0f;
    pxMax(iround(q.x), iround(q.y), (random8() < 30) ? CRGB(255, 255, 255) : scaled(q.c, k));
  }
}

// ---------- 9. Texto ----------
static uint8_t textCols[400];
static int     textLen = 0;
static bool    showingCustomMsg = false;

void buildText(const char* s) {
  textLen = 0;
  for (int i = 0; s[i] && textLen < (int)sizeof(textCols) - 6; i++) {
    const uint8_t* g = glyph(s[i]);
    for (uint8_t c = 0; c < 5; c++) textCols[textLen++] = g[c];
    textCols[textLen++] = 0;
  }
}

void fxText(bool init, float t, float dt) {
  static CRGBPalette16 pal = gp_text;
  static float acc, spLife;
  static int col, spX, spY;
  static uint8_t msg;

  if (init) {
    if (showingCustomMsg) {
      buildText(liveMessage);
    } else {
      msg = 0;
      buildText(MESSAGES[msg]);
    }
    col = -MATRIX_W; acc = 0; spLife = 0;
  }

  acc += dt;
  while (acc >= 1.0f / TEXT_SPEED) {
    acc -= 1.0f / TEXT_SPEED;
    if (++col > textLen) {
      col = -MATRIX_W;
      if (showingCustomMsg) {
        showingCustomMsg = false;
      }
      msg = (msg + 1) % N_MESSAGES;
      buildText(MESSAGES[msg]);
    }
  }

  clearT();
  for (int x = 0; x < MATRIX_W; x++) {
    int c = col + x;
    if (c < 0 || c >= textLen) continue;
    CRGB color = ColorFromPalette(pal, (uint8_t)(c * 5 - (int)(t * 80.0f)), 255, LINEARBLEND);
    for (uint8_t row = 0; row < 7; row++)
      if ((textCols[c] >> row) & 1) px(x, row, color);
  }

  spLife -= dt;
  if (spLife <= -0.06f) {
    for (uint8_t tries = 0; tries < 12; tries++) {
      int x = random8(MATRIX_W), y = random8(7);
      if (at(x, y)) { spX = x; spY = y; spLife = 0.06f; break; }
    }
  }
  if (spLife > 0 && at(spX, spY)) px(spX, spY, CRGB(255, 255, 255));
}

// ---------- 10. Nieve nocturna acumulable ----------
void fxSnow(bool init, float t, float dt) {
  struct Flake { float x, y, vy, phase; bool active; };
  constexpr int NFLAKES = 28;
  static Flake fl[NFLAKES];
  static uint8_t snowH[MATRIX_W];
  static float spawnAcc, clearTimer;

  auto resetSnow = [&]() {
    memset(snowH, 0, sizeof(snowH));
    for (auto& f : fl) f.active = false;
    spawnAcc = 0;
    clearTimer = 0;
  };

  if (init) resetSnow();

  uint16_t totalH = 0;
  for (uint8_t x = 0; x < MATRIX_W; x++) totalH += snowH[x];
  if (totalH > MATRIX_W * 3) {
    clearTimer += dt;
    if (clearTimer > 1.5f) resetSnow();
  }

  clearT();

  uint8_t starB = (((int)(t * 4.0f)) & 1) ? 255 : 140;
  px(3, 1, CRGB(starB, starB, (uint8_t)(starB * 0.7f)));

  const CRGB pine(0, 75, 15);
  px(20, 2, pine);
  px(19, 3, pine); px(20, 3, pine); px(21, 3, pine);
  px(18, 4, pine); px(19, 4, pine); px(20, 4, pine); px(21, 4, pine); px(22, 4, pine);
  px(18, 5, pine); px(19, 5, pine); px(20, 5, pine); px(21, 5, pine); px(22, 5, pine);
  px(20, 6, CRGB(70, 35, 10)); px(20, 7, CRGB(70, 35, 10));

  for (uint8_t x = 0; x < MATRIX_W; x++) {
    for (uint8_t h = 0; h < snowH[x]; h++) {
      px(x, MATRIX_H - 1 - h, CRGB(170, 185, 210));
    }
  }

  spawnAcc += dt;
  if (spawnAcc > 0.09f && clearTimer == 0) {
    spawnAcc = 0;
    for (auto& f : fl) if (!f.active) {
      f.active = true;
      f.x = random8(MATRIX_W);
      f.y = 0;
      f.vy = frand(3.5f, 6.5f);
      f.phase = frand(0, 6.28f);
      break;
    }
  }

  for (auto& f : fl) {
    if (!f.active) continue;
    f.y += f.vy * dt;
    float swayX = f.x + sinf(t * 2.5f + f.phase) * 0.8f;
    int xi = (iround(swayX) + MATRIX_W) % MATRIX_W;
    int yi = iround(f.y);
    int floorY = MATRIX_H - 1 - snowH[xi];

    if (yi >= floorY) {
      f.active = false;
      if (snowH[xi] < 5) {
        uint8_t leftH  = (xi > 0) ? snowH[xi - 1] : snowH[xi];
        uint8_t rightH = (xi < MATRIX_W - 1) ? snowH[xi + 1] : snowH[xi];
        if (snowH[xi] <= leftH && snowH[xi] <= rightH) snowH[xi]++;
        else if (leftH < snowH[xi]) snowH[xi - 1]++;
        else if (rightH < snowH[xi]) snowH[xi + 1]++;
      }
    } else {
      pxMax(xi, yi, CRGB(230, 240, 255));
    }
  }
}

// ---------- 11. Bastones de caramelo ----------
static const char* const CANE[8] = {
  "..XXX...", ".XXXXX..", ".XX.XX..", ".XX.XX..",
  "....XX..", "....XX..", "....XX..", "....XX..",
};

void fxCanes(bool init, float t, float dt) {
  clearT();
  int ph    = (int)(t * 5.0f);
  int shine = (int)(t * 12.0f) % (MATRIX_W + 16) - 8;
  for (uint8_t p = 0; p < NUM_PANELS; p++) {
    bool mirror = (p == 1);
    for (uint8_t y = 0; y < 8; y++)
      for (uint8_t x = 0; x < 8; x++) {
        char ch = CANE[y][mirror ? 7 - x : x];
        if (ch != 'X') continue;
        int gx = p * PANEL_W + x;
        CRGB c = (((gx + y + ph) / 2) % 2) ? CRGB(220, 0, 10) : CRGB(170, 170, 170);
        if (gx + y / 2 == shine) c = CRGB(255, 255, 255);
        px(gx, y, c);
      }
  }
}

// ---------- 12. Persecucion ----------
static const char* const GINGER_A[7] = { ".BBB.", ".WBW.", ".BBB.", "BBWBB", ".BWB.", ".B.B.", "B...B" };
static const char* const GINGER_B[7] = { ".BBB.", ".WBW.", ".BBB.", "BBWBB", ".BWB.", ".B.B.", ".B.B." };
static const char* const SNOWMAN[6]  = { ".RRR.", ".WWWO", ".GGG.", "WWWWW", "WWWWW", ".WWW." };

CRGB chaseColor(char ch) {
  switch (ch) {
    case 'B': return CRGB(150, 65, 10);
    case 'W': return CRGB(200, 200, 210);
    case 'R': return CRGB(210, 0, 0);
    case 'G': return CRGB(0, 180, 30);
    case 'O': return CRGB(255, 110, 0);
    default:  return CRGB::Black;
  }
}

void fxChase(bool init, float t, float dt) {
  static float x, wait;
  constexpr float SPEED = 9.0f;
  constexpr int   GAP = 8;
  if (init) { x = -6; wait = 0; }

  if (wait > 0) wait -= dt;
  else {
    x += SPEED * dt;
    if (x - 2 * GAP > MATRIX_W + 1) { x = -6; wait = 0.8f; }
  }

  clearT();
  int xi = (int)floorf(x);
  bool legs = ((int)(t * 10.0f)) & 1;
  drawSprite(legs ? GINGER_B : GINGER_A, 7, xi, 1, chaseColor);

  for (int k = 1; k <= 2; k++) {
    int hop = (sinf(t * 9.0f + k * 1.6f) > 0) ? 1 : 2;
    drawSprite(SNOWMAN, 6, xi - k * GAP, hop, chaseColor);
  }
}

// ---------- 13. Papa Noel ----------
static const char* const SANTA_FACE[8] = {
  "...RRR..",
  "..RRRRRW",
  ".WWWWWW.",
  ".SESSES.",
  ".WSNNSW.",
  ".WWWWWW.",
  "..WWWW..",
  "...WW...",
};
static bool gSantaBlink = false, gSantaMouth = false;

CRGB santaColor(char ch) {
  switch (ch) {
    case 'R': return CRGB(210, 0, 0);
    case 'W': return CRGB(200, 200, 205);
    case 'S': return CRGB(200, 110, 70);
    case 'E': return gSantaBlink ? CRGB(200, 110, 70) : CRGB(30, 30, 120);
    case 'N': return CRGB(255, 40, 40);
    default:  return CRGB::Black;
  }
}

void fxSanta(bool init, float t, float dt) {
  float c = fmodf(t, 2.8f);
  int   ho = -1;
  if (c < 1.5f) { int k = (int)(c / 0.5f); if (fmodf(c, 0.5f) < 0.35f) ho = k; }
  gSantaMouth = (ho >= 0);
  gSantaBlink = (c > 1.9f && c < 2.05f) || (c > 2.35f && c < 2.45f);

  clearT();
  drawSprite(SANTA_FACE, 8, 0, 0, santaColor);
  if (gSantaMouth) { px(3, 6, CRGB(140, 0, 0)); px(4, 6, CRGB(140, 0, 0)); }

  if (ho >= 0) {
    static const CRGB hoCol[3] = { CRGB(255, 0, 0), CRGB(220, 220, 220), CRGB(0, 220, 40) };
    const char* txt = "HO";
    int x0 = 11 + (ho - 1) * 2;
    for (int i = 0; i < 2; i++) {
      const uint8_t* g = glyph(txt[i]);
      for (int col = 0; col < 5; col++)
        for (int row = 0; row < 7; row++)
          if ((g[col] >> row) & 1) px(x0 + i * 6 + col, row, hoCol[ho]);
    }
  }
}

// ---------- 14. OVNI navideño ----------
static const char* const UFO[3] = {
  "...DDDDD...",
  "SLSLSLSLSLS",
  "..SSSSSSS..",
};
static const char* const ALIEN_A[5] = { ".T.T.", "AAAAA", "A.A.A", ".AAA.", ".A.A." };
static const char* const ALIEN_B[5] = { ".T.T.", "AAAAA", "A.A.A", ".AAA.", "A...A" };
static uint8_t gUfoStep = 0, gUfoLight = 0;
static bool    gAlienTip = false;

CRGB ufoColor(char ch) {
  static const CRGB lights[5] = { CRGB(255, 0, 0), CRGB(0, 255, 0), CRGB(0, 70, 255),
                                  CRGB(255, 150, 0), CRGB(255, 0, 160) };
  switch (ch) {
    case 'A': return CRGB(0, 255, 0);
    case 'T': return gAlienTip ? CRGB(255, 0, 0) : CRGB(255, 200, 0);
    case 'D': return CRGB(0, 90, 130);
    case 'S': return CRGB(120, 120, 140);
    case 'L': return lights[(gUfoLight++ + gUfoStep) % 5];
    default:  return CRGB::Black;
  }
}

static void drawGift(int x0, int y0) {
  for (int y = y0; y < y0 + 3; y++)
    for (int x = x0; x < x0 + 3; x++) px(x, y, (x == x0 + 1) ? CRGB(255, 170, 0) : CRGB(210, 0, 0));
}

void fxUFO(bool init, float t, float dt) {
  static float c;
  if (init) c = 0;
  c += dt;
  if (c > 8.0f) c = 0;

  constexpr float HX = 6.0f;
  constexpr int   GX = 19;
  float ux = HX, uy = 0, ax = 9, ay = -6;
  bool beam = false, carry = false, walk = false, giftOnGround = false;

  if (c < 1.5f)      { ux = MATRIX_W - (MATRIX_W - HX) * smooth01(c / 1.5f); giftOnGround = true; }
  else if (c < 2.5f) { beam = true; ay = -4.0f + 7.0f * smooth01((c - 1.5f) / 1.0f); giftOnGround = true; }
  else if (c < 3.0f) { ay = 3; giftOnGround = true; }
  else if (c < 4.0f) { ay = 3; ax = 9 + 5.0f * (c - 3.0f); walk = true; giftOnGround = true; }
  else if (c < 4.5f) { ax = 14; ay = 3 - (((int)((c - 4.0f) * 8.0f)) & 1); giftOnGround = true; }
  else if (c < 5.5f) { ay = 3; ax = 14 - 5.0f * (c - 4.5f); walk = true; carry = true; }
  else if (c < 6.5f) { beam = true; carry = true; ax = 9; ay = 3.0f - 7.0f * smooth01((c - 5.5f) / 1.0f); }
  else if (c < 7.3f) { float k = (c - 6.5f) / 0.8f; ux = HX + 22.0f * k * k; uy = -6.0f * k * k; }
  else               { ux = 99; if (c > 7.6f) giftOnGround = true; }

  gUfoStep  = (uint8_t)(t * ((c > 6.0f && c < 7.3f) ? 20.0f : 8.0f));
  gUfoLight = 0;
  gAlienTip = ((int)(t * 8.0f)) & 1;

  clearT();

  if (beam) {
    int st = (int)(t * 12.0f);
    for (int y = 3; y < 8; y++)
      for (int x = 9; x <= 13; x++)
        px(x, y, (((y + st) % 3) == 0) ? CRGB(0, 160, 190) : CRGB(0, 55, 70));
  }

  int axi = iround(ax), ayi = iround(ay);
  if (ayi > -5) drawSprite((walk && (((int)(c * 10.0f)) & 1)) ? ALIEN_B : ALIEN_A, 5, axi, ayi, ufoColor);
  if (giftOnGround) drawGift(GX, 5);
  if (carry) drawGift(axi + 5, ayi + 2);

  drawSprite(UFO, 3, iround(ux), iround(uy), ufoColor);
}

// ---------- 15. JUEGO INTERACTIVO: Santa Runner (Estilo Mario / Dino) ----------
void fxRunnerGame(bool init, float t, float dt) {
  struct Obs { float x; uint8_t h, type; bool active, scored; };
  constexpr int MAX_OBS = 3;
  static Obs obs[MAX_OBS];
  static float playerY, playerVy, spawnTimer, deadTimer, speed, jumpBuffer;
  static uint8_t score, level;
  static float levelT;                               // > 0: pausa de "subiste de nivel"
  static bool dead, onGround;

  auto resetGame = [&]() {
    playerY = 4.0f;
    playerVy = 0.0f;
    spawnTimer = 0.8f;
    deadTimer = 0.0f;
    speed = 9.5f;
    jumpBuffer = 0.0f;
    score = 0;
    level = 1;
    levelT = 0.0f;
    dead = false;
    onGround = true;
    gameJumpReq = false;
    for (auto& o : obs) o.active = false;
  };

  if (init) resetGame();

  if (dead) {
    deadTimer += dt;
    clearT();
    if (deadTimer < 0.35f) {
      fill_solid(tgt, NUM_LEDS, CRGB(140, 0, 0));
    } else {
      char buf[4];
      snprintf(buf, sizeof(buf), "%d", score);
      int startX = (score >= 10) ? 7 : 10;
      for (int i = 0; buf[i]; i++) {
        const uint8_t* g = glyph(buf[i]);
        for (int col = 0; col < 5; col++)
          for (int row = 0; row < 7; row++)
            if ((g[col] >> row) & 1) px(startX + i * 6 + col, row, CRGB(255, 200, 0));
      }
    }
    if (deadTimer > 2.0f || (deadTimer > 0.45f && gameJumpReq)) resetGame();
    return;
  }

  // Pausa breve al subir de nivel (estilo Tetris): muestra "LV n"
  if (levelT > 0) {
    levelT -= dt;
    gameJumpReq = false;
    clearT();
    char buf[4];
    snprintf(buf, sizeof(buf), "LV%d", level);
    CRGB col = CHSV((uint8_t)(level * 36), 255, 255);
    if (fmodf(levelT, 0.3f) < 0.06f) col = CRGB(255, 255, 255);
    for (int i = 0; buf[i]; i++) {
      const uint8_t* g = glyph(buf[i]);
      for (int c = 0; c < 5; c++)
        for (int row = 0; row < 7; row++)
          if ((g[c] >> row) & 1) px(3 + i * 6 + c, row, col);
    }
    return;
  }

  if (gameJumpReq) {
    gameJumpReq = false;
    jumpBuffer = 0.18f;
  }
  if (jumpBuffer > 0) jumpBuffer -= dt;

  if (jumpBuffer > 0 && onGround) {
    jumpBuffer = 0;
    playerVy = -14.8f;
    onGround = false;
  }

  if (!onGround) {
    playerVy += 31.0f * dt;
    playerY  += playerVy * dt;
    if (playerY >= 4.0f) {
      playerY = 4.0f;
      playerVy = 0.0f;
      onGround = true;
    }
  }

  spawnTimer -= dt;
  if (spawnTimer <= 0) {
    // mas obstaculos por nivel; minimo 1,05 s (> 0,95 s de vuelo del salto)
    spawnTimer = max(1.05f, frand(1.45f, 2.25f) - 0.1f * (level - 1));
    for (auto& o : obs) if (!o.active) {
      o.active = true;
      o.x = MATRIX_W;
      o.h = (random8() < 190 - 12 * level) ? 1 : 2;  // mas obstaculos altos en niveles altos
      o.type = random8(2);
      o.scored = false;
      break;
    }
  }

  clearT();

  int shift = (int)(t * speed);
  for (uint8_t x = 0; x < MATRIX_W; x++) {
    px(x, 7, (((x + shift) % 4) == 0) ? CRGB(110, 130, 165) : CRGB(190, 205, 225));
  }

  px((24 - ((int)(t * 2.0f) % 24)) % 24, 1, CRGB(50, 50, 75));
  px((24 - ((int)(t * 3.0f + 11) % 24)) % 24, 2, CRGB(40, 40, 65));

  int py = iround(playerY);

  for (auto& o : obs) {
    if (!o.active) continue;
    o.x -= speed * dt;
    int ox = iround(o.x);
    if (ox < -2) { o.active = false; continue; }

    if (!o.scored && ox < 3) {
      o.scored = true;
      if (score < 99) score++;
      uint8_t newLevel = 1 + score / 5;              // un nivel cada 5 obstaculos
      if (newLevel > level && level < 9) {
        level = newLevel;
        speed = 9.5f + 1.4f * (level - 1);           // 9,5 px/s en nivel 1 -> 20,7 px/s en nivel 9
        levelT = 1.0f;
      }
    }

    for (uint8_t dy = 0; dy < o.h; dy++) {
      int oy = 6 - dy;
      if (o.type == 0) {
        px(ox, oy, (dy == o.h - 1) ? CRGB(255, 190, 0) : CRGB(220, 0, 0));
      } else {
        px(ox, oy, (dy == o.h - 1) ? CRGB(255, 220, 0) : CRGB(0, 180, 30));
      }

      if ((ox == 3 || ox == 4) && (oy >= py && oy <= py + 2)) {
        dead = true;
        deadTimer = 0;
      }
    }
  }

  bool step = onGround && (((int)(t * 12.0f)) & 1);
  px(3, py,     CRGB(230, 0, 0));
  px(4, py,     CRGB(255, 255, 255));
  px(3, py + 1, CRGB(255, 255, 255));
  px(4, py + 1, CRGB(255, 195, 155));
  px(3, py + 2, step ? CRGB(230, 0, 0) : CRGB(40, 40, 50));
  px(4, py + 2, step ? CRGB(40, 40, 50) : CRGB(230, 0, 0));

  for (uint8_t i = 0; i < score && i < MATRIX_W; i++) {
    pxMax(i, 0, CRGB(0, 130, 35));
  }
}

// ---------- 15. JUEGO: Tragamonedas navideño (3 rodillos, uno por matriz) ----------
// Cada matriz es un rodillo: ventana de 6x6 para el simbolo y un marco de 28
// lamparitas en el borde que corre tipo cartel de Las Vegas.
// Los rodillos giran a 45 px/s y frenan solos, escalonados, con rebote (easeOutBack).
// El resultado se decide al arrancar el giro y se "siembra" en la ranura de llegada
// del rodillo, que todavia no es visible cuando empieza el frenado.
constexpr int SLOT_NSYM  = 6;
constexpr int SLOT_PITCH = 7;                       // 6 filas de simbolo + 1 de separacion
constexpr int SLOT_L     = SLOT_NSYM * SLOT_PITCH;  // 42 filas por vuelta de rodillo

static const char* const SLOT_SYM[SLOT_NSYM][6] = {
  { "RRRRRR", "....RR", "...RR.", "..RR..", "..RR..", "..RR.." },   // 7
  { "..YY..", ".YYYY.", ".YYYY.", ".YYYY.", "YYYYYY", "..WW.." },   // campana
  { "..GG..", ".GGGG.", "..GG..", ".GGGG.", "GGGGGG", "..TT.." },   // arbol
  { ".Y..Y.", "..YY..", "RRYYRR", "YYYYYY", "RRYYRR", "RRYYRR" },   // regalo
  { "..SS..", "..SS..", "SSSSSS", ".SSSS.", ".SSSS.", "SS..SS" },   // estrella
  { ".RWRW.", "WR..RW", "RW..WR", "....RW", "....WR", "....RW" },   // baston (trazo de 2 px)
};

CRGB slotColor(char ch) {
  switch (ch) {
    case 'R': return CRGB(230, 0, 0);
    case 'Y': return CRGB(255, 150, 0);
    case 'G': return CRGB(0, 200, 30);
    case 'T': return CRGB(110, 50, 10);
    case 'W': return CRGB(210, 210, 210);
    case 'S': return CRGB(255, 235, 90);
    default:  return CRGB::Black;
  }
}

// Fila superior visible de la tira para una posicion dada (los simbolos bajan al aumentar pos)
static int slotTopRow(float pos) {
  int pi = (int)floorf(fmodf(pos, (float)SLOT_L));
  return ((SLOT_L - pi) % SLOT_L + SLOT_L) % SLOT_L;
}

static bool slotVisible(int q, int s) {
  for (int k = -1; k <= 1; k++) {
    int a = s * SLOT_PITCH + k * SLOT_L;
    if (a <= q + 5 && a + 6 >= q) return true;
  }
  return false;
}

// Posicion i (0..27) del marco de un panel, en sentido horario desde arriba a la izquierda
static void slotRingXY(uint8_t i, int& x, int& y) {
  if (i < 8)       { x = i;       y = 0; }
  else if (i < 15) { x = 7;       y = i - 7; }
  else if (i < 22) { x = 21 - i;  y = 7; }
  else             { x = 0;       y = 28 - i; }
}

void fxSlot(bool init, float t, float dt) {
  constexpr float SPIN_V = 45.0f;                   // px/s
  constexpr float C1 = 1.2f, C3 = C1 + 1.0f;        // easeOutBack: v(0) = 3*C3 - 2*C1 = 4.2 * dist/dur
  static const uint8_t baseStrip[3][SLOT_NSYM] = { { 0, 1, 2, 3, 4, 5 }, { 3, 5, 1, 0, 2, 4 }, { 2, 4, 0, 5, 3, 1 } };
  struct Reel { uint8_t strip[SLOT_NSYM]; float pos, start, dist, dur, el, stopAt; uint8_t state, land; };
  struct Coin { float x, y, vx, vy, life; bool alive; };
  enum : uint8_t { S_IDLE, S_SPIN, S_RESULT };
  static Reel R[3];
  static Coin coins[45];
  static uint8_t phase, win, matchMask, flashF, dry;   // dry: tiradas seguidas sin premio mayor
  static float phT, chaseAcc;
  static uint16_t step;

  if (init) {
    for (int i = 0; i < 3; i++) {
      memcpy(R[i].strip, baseStrip[i], SLOT_NSYM);
      R[i].pos = random8(SLOT_NSYM) * SLOT_PITCH;
      R[i].state = 0;
    }
    for (auto& c : coins) c.alive = false;
    phase = S_IDLE; phT = 0; win = 0; matchMask = 0; flashF = 0; chaseAcc = 0; step = 0; dry = 0;
  }

  phT += dt;

  // ---- arranque del giro: pedido desde el celular, o automatico en modo demostracion ----
  bool wantSpin = false;
  if (slotSpinReq) { slotSpinReq = false; if (phase != S_SPIN) wantSpin = true; }

  if (wantSpin) {
    uint8_t res[3], r = random8();
    // 30 % tres iguales, 40 % dos iguales, 30 % al azar; y "pozo garantizado":
    // si van 4 tiradas seguidas sin premio mayor, la 5a lo da (~1 cada 2,5 tiradas en promedio)
    bool jackpot = (r < 77) || (dry >= 4);
    if (jackpot) {
      uint8_t s = random8(SLOT_NSYM); res[0] = res[1] = res[2] = s;
    } else if (r < 179) {
      uint8_t s = random8(SLOT_NSYM), o = (s + 1 + random8(SLOT_NSYM - 1)) % SLOT_NSYM, odd = random8(3);
      for (int i = 0; i < 3; i++) res[i] = (i == odd) ? o : s;
    } else {                                        // resto: al azar
      for (int i = 0; i < 3; i++) res[i] = random8(SLOT_NSYM);
    }
    for (int i = 0; i < 3; i++) {
      int q = slotTopRow(R[i].pos);
      for (int s = 0; s < SLOT_NSYM; s++) if (!slotVisible(q, s)) R[i].strip[s] = baseStrip[i][s];
      R[i].state  = 1;
      R[i].land   = res[i];
      R[i].stopAt = 0.9f + 0.55f * i + frand(0.0f, 0.2f);
    }
    phase = S_SPIN; phT = 0; win = 0; matchMask = 0; flashF = 3;
  }

  // ---- dinamica de los rodillos ----
  for (int i = 0; i < 3; i++) {
    Reel& r = R[i];
    if (r.state == 1) {
      r.pos += SPIN_V * dt;
      if (phT >= r.stopAt) {
        float target = ceilf((r.pos + SPIN_V * 0.8f / 4.2f) / SLOT_PITCH) * SLOT_PITCH;   // frenado en ~0,8..1,5 s
        int slot = slotTopRow(target) / SLOT_PITCH;
        r.strip[slot] = r.land;                     // ranura de llegada: aun fuera de la ventana
        r.start = r.pos; r.dist = target - r.pos; r.dur = 4.2f * r.dist / SPIN_V; r.el = 0;
        r.state = 2;
      }
    } else if (r.state == 2) {
      r.el += dt;
      float u = clampf(r.el / r.dur, 0.0f, 1.0f), um = u - 1.0f;
      r.pos = r.start + r.dist * (1.0f + C3 * um * um * um + C1 * um * um);
      if (u >= 1.0f) {
        r.pos = r.start + r.dist;
        if (r.pos > 1000.0f * SLOT_L) r.pos = fmodf(r.pos, (float)SLOT_L);
        r.state = 0;
      }
    }
  }

  // ---- evaluacion del resultado ----
  if (phase == S_SPIN && R[0].state == 0 && R[1].state == 0 && R[2].state == 0) {
    uint8_t s[3];
    for (int i = 0; i < 3; i++) s[i] = R[i].strip[slotTopRow(R[i].pos) / SLOT_PITCH];
    if (s[0] == s[1] && s[1] == s[2]) { win = 2; matchMask = 7; dry = 0; }
    else if (s[0] == s[1])            { win = 1; matchMask = 3; }
    else if (s[1] == s[2])            { win = 1; matchMask = 6; }
    else if (s[0] == s[2])            { win = 1; matchMask = 5; }
    else                              { win = 0; matchMask = 0; }
    if (win != 2 && dry < 255) dry++;
    if (win == 2) {
      for (auto& c : coins) {
        c.alive = true; c.x = frand(1.0f, MATRIX_W - 2.0f); c.y = 7.0f;
        c.vx = frand(-5.0f, 5.0f); c.vy = -frand(10.0f, 17.0f); c.life = frand(1.2f, 2.0f);
      }
    }
    phase = S_RESULT; phT = 0;
  }
  if (phase == S_RESULT && phT > (win == 2 ? 4.5f : (win == 1 ? 1.6f : 0.6f))) { phase = S_IDLE; phT = 0; }

  // Premio: mas brillo (x3 con tres iguales, x1,8 con dos iguales)
  if (phase == S_RESULT && win == 2) brightBoost = 3.0f;
  else if (phase == S_RESULT && win == 1) brightBoost = 1.8f;

  // ---- velocidad del marco: lento en reposo, rapido girando, frenetico al ganar ----
  float rate = (phase == S_SPIN) ? 20.0f : ((phase == S_RESULT && win) ? 14.0f : 6.0f);
  chaseAcc += dt * rate;
  while (chaseAcc >= 1.0f) { chaseAcc -= 1.0f; step++; }

  clearT();

  // ---- premio mayor: "WIN!" a toda la pantalla, colores girando y destellos ----
  if (phase == S_RESULT && win == 2 && phT > 0.6f) {
    static const char WIN_TXT[] = "WIN!";
    bool flashW = fmodf(phT, 0.4f) < 0.07f;
    for (int i = 0; i < 4; i++) {
      const uint8_t* g = glyph(WIN_TXT[i]);
      CRGB col = flashW ? CRGB(255, 255, 255) : CRGB(CHSV((uint8_t)(i * 64 + (int)(phT * 300.0f)), 255, 255));
      for (int c = 0; c < 5; c++)
        for (int row = 0; row < 7; row++)
          if ((g[c] >> row) & 1) px(1 + i * 6 + c, row, col);
    }
    for (uint8_t x = 0; x < MATRIX_W; x++)
      if (((x + step) & 1) == 0) px(x, 7, CRGB(CHSV((uint8_t)(x * 10 + step * 15), 255, 255)));
    for (auto& c : coins) {
      if (!c.alive) continue;
      c.life -= dt;
      c.vy += 25.0f * dt; c.x += c.vx * dt; c.y += c.vy * dt;
      if (c.life <= 0 || c.y > 8.5f) { c.alive = false; continue; }
      pxMax(iround(c.x), iround(c.y), (random8() < 60) ? CRGB(255, 255, 255) : CRGB(255, 180, 0));
    }
    if (flashF) flashF--;
    return;
  }

  // ---- rodillos ----
  for (int p = 0; p < 3; p++) {
    const Reel& r = R[p];
    bool blinkOff = (phase == S_RESULT && ((matchMask >> p) & 1) && (((int)(phT * 8.0f)) & 1));
    if (blinkOff) continue;
    int q = slotTopRow(r.pos);
    for (int row = 0; row < 6; row++) {
      int sr  = (q + row) % SLOT_L;
      int rr  = sr % SLOT_PITCH;
      if (rr == 6) continue;                        // separacion entre simbolos
      const char* line = SLOT_SYM[r.strip[sr / SLOT_PITCH]][rr];
      for (int col = 0; col < 6; col++) {
        if (line[col] == '.') continue;
        CRGB c = slotColor(line[col]);
        if (r.state == 1) c.nscale8(170);           // leve "desenfoque" a toda velocidad
        px(p * PANEL_W + 1 + col, 1 + row, c);
      }
    }
  }

  // ---- monedas del premio mayor ----
  for (auto& c : coins) {
    if (!c.alive) continue;
    c.life -= dt;
    c.vy += 25.0f * dt; c.x += c.vx * dt; c.y += c.vy * dt;
    if (c.life <= 0 || c.y > 8.5f) { c.alive = false; continue; }
    pxMax(iround(c.x), iround(c.y), (random8() < 60) ? CRGB(255, 255, 255) : CRGB(255, 180, 0));
  }

  // ---- marco tipo cartel de Las Vegas ----
  for (uint8_t p = 0; p < 3; p++) {
    for (uint8_t i = 0; i < 28; i++) {
      int x, y;
      slotRingXY(i, x, y);
      uint16_t gi = p * 28 + i;
      CRGB c = CRGB::Black;
      if (flashF) c = CRGB(255, 255, 255);                                       // tiron de palanca
      else if (phase == S_RESULT && win == 2) { if (((gi + step) & 1) == 0) c = CHSV((gi * 9 + step * 12) & 255, 255, 255); }
      else if (phase == S_RESULT && win == 1) { if (step & 1) c = CRGB(255, 170, 30); }
      else {
        uint8_t m = (gi + step) % 3;
        if (m == 0) c = CRGB(255, 170, 40);
        else if (m == 1 && phase == S_SPIN) c = CRGB(200, 0, 0);
      }
      if (c) px(p * PANEL_W + x, y, c);
    }
  }
  if (flashF) flashF--;
}

// ---------- Diagnostico de mapeo ----------
void fxMapTest(bool init, float t, float dt) {
  clearT();
  for (uint8_t p = 0; p < NUM_PANELS; p++) {
    px(p * PANEL_W, 0, CRGB(255, 0, 0));
    px(p * PANEL_W + PANEL_W - 1, 0, CRGB(0, 255, 0));
    px(p * PANEL_W, PANEL_H - 1, CRGB(0, 0, 255));
  }
  uint16_t i = (millis() / 120) % NUM_LEDS;
  px(i % MATRIX_W, i / MATRIX_W, CRGB(80, 80, 80));
}

// =========================================================
//                      SECUENCIADOR
// =========================================================
using EffectFn = void (*)(bool, float, float);
struct Effect { const char* name; EffectFn fn; uint32_t durMs; };

Effect effects[] = {
  { "Fuegos artificiales", fxFireworks,    2 * EFFECT_DURATION_MS }, // idx 0
  { "Gran final",          fxFinale,       2 * EFFECT_DURATION_MS }, // idx 1
  { "El Grinch",           fxGrinch,       EFFECT_DURATION_MS },     // idx 2
  { "Expreso Polar",       fxPolarExpress, EFFECT_DURATION_MS },     // idx 3
  { "Trineo",              fxSleigh,       EFFECT_DURATION_MS },     // idx 4
  { "Medias navidenas",    fxStockings,    EFFECT_DURATION_MS },     // idx 5
  { "Guirnalda",           fxStringLights, EFFECT_DURATION_MS },     // idx 6
  { "Regalo sorpresa",     fxGift,         EFFECT_DURATION_MS },     // idx 7
  { "Texto",               fxText,         EFFECT_DURATION_MS },     // idx 8
  { "Nieve nocturna",      fxSnow,         EFFECT_DURATION_MS },     // idx 9
  { "Bastones",            fxCanes,        EFFECT_DURATION_MS },     // idx 10
  { "Persecucion",         fxChase,        EFFECT_DURATION_MS },     // idx 11
  { "Papa Noel",           fxSanta,        EFFECT_DURATION_MS },     // idx 12
  { "OVNI navideño",       fxUFO,          EFFECT_DURATION_MS },     // idx 13
  { "Tragamonedas",        fxSlot,         EFFECT_DURATION_MS },     // idx 14 (solo por Wi-Fi)
  { "Juego Santa Runner",  fxRunnerGame,   EFFECT_DURATION_MS },     // idx 15 (solo por Wi-Fi)
};
constexpr uint8_t N_EFFECTS      = sizeof(effects) / sizeof(effects[0]);
constexpr uint8_t N_AUTO_EFFECTS = N_EFFECTS - 2;   // Tragamonedas y Runner quedan fuera del ciclo automatico
static_assert(N_EFFECTS == IDX_GAME + 1 && IDX_SLOT == IDX_GAME - 1,
              "Los juegos deben ser las dos ultimas entradas de la tabla (fuera del ciclo automatico)");

CRGB*    bufCur = bufA;
CRGB*    bufNxt = bufB;
uint8_t  cur = 0, nxt = 0;
bool     curInit = true, nxtInit = false, inTrans = false;
uint32_t curStart = 0, nxtStart = 0;
float    curT = 0, nxtT = 0;            // tiempo de efecto escalado por speedMul
float    transT = 0;

// Los juegos corren siempre a velocidad real
static inline bool isGame(uint8_t idx) { return idx == IDX_GAME || idx == IDX_SLOT; }
uint32_t lastFrameUs = 0;

void jumpToEffect(uint8_t idx) {
  if (MAPPING_TEST || idx >= N_EFFECTS) return;
  if (cur == idx && !inTrans) {
    curInit = true;
    curStart = millis();
    curT = 0;
    return;
  }
  nxt = idx;
  nxtInit = true; inTrans = true; transT = 0;
  nxtStart = millis(); nxtT = 0;
  Serial.printf("Salto a efecto: %s\n", effects[nxt].name);
}

void startTransition() {
  if (MAPPING_TEST || inTrans) return;
  uint8_t nextIdx = (forcedEffect >= 0 && forcedEffect < N_EFFECTS)
                    ? (uint8_t)forcedEffect
                    : (uint8_t)((cur + 1) % N_AUTO_EFFECTS);
  nxt = nextIdx;
  nxtInit = true; inTrans = true; transT = 0;
  nxtStart = millis(); nxtT = 0;
  Serial.printf("Efecto: %s\n", effects[nxt].name);
}

void outputFrame(const CRGB* src) {
  for (uint8_t y = 0; y < MATRIX_H; y++)
    for (uint8_t x = 0; x < MATRIX_W; x++)
      leds[XY(x, y)] = src[y * MATRIX_W + x];
}

// ===================== INTERFAZ WEB EMBEDIDA =====================
const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width,initial-scale=1,user-scalable=no">
<title>Arbolito LED</title>
<style>
  body{font-family:sans-serif;background:#111;color:#eee;text-align:center;padding:12px;margin:0;user-select:none}
  h2{color:#ff3b3b;margin:5px 0}
  .card{background:#1e1e1e;border-radius:12px;padding:14px;margin:10px auto;max-width:400px;box-shadow:0 4px 10px rgba(0,0,0,0.5)}
  button{background:#d92626;color:#fff;border:none;padding:12px 16px;border-radius:8px;font-size:16px;margin:4px;cursor:pointer;font-weight:bold}
  button.green{background:#1e8e3e}
  button.gold{background:#e39d00;color:#111;width:94%;font-size:17px;padding:14px}
  button.game{background:#0088cc;color:#fff;width:94%;font-size:20px;padding:24px;border-radius:12px;touch-action:manipulation}
  button.game:active{background:#00aaff;transform:scale(0.98)}
  button.slot{background:#8e1ec9;color:#fff;width:94%;font-size:20px;padding:24px;border-radius:12px;touch-action:manipulation}
  button.slot:active{background:#b04ae6;transform:scale(0.98)}
  input[type=text]{width:64%;padding:10px;border-radius:8px;border:none;font-size:16px}
  select,input[type=range]{width:94%;padding:10px;font-size:16px;border-radius:8px;margin-top:8px}
</style>
</head>
<body>
  <h2>Arbolito Navide&ntilde;o 24x8</h2>

  <div class="card">
    <button class="game" ontouchstart="jump(event)" onmousedown="jump(event)">SALTAR (SANTA RUNNER)</button>
    <div style="font-size:12px;color:#aaa;margin-top:6px">Toca para iniciar y saltar regalos en la nieve</div>
  </div>

  <div class="card">
    <button class="slot" ontouchstart="spin(event)" onmousedown="spin(event)">TIRAR PALANCA (TRAGAMONEDAS)</button>
    <div style="font-size:12px;color:#aaa;margin-top:6px">Tres iguales: premio mayor</div>
  </div>

  <div class="card">
    <button class="gold" onclick="fetch('/fire')">LANZAR FUEGO ARTIFICIAL</button>
  </div>

  <div class="card">
    <b>Enviar Saludo en Vivo:</b><br><br>
    <input type="text" id="msg" maxlength="40" placeholder="Ej: SALUD FAMILIA">
    <button class="green" onclick="sendMsg()">Enviar</button>
  </div>

  <div class="card">
    <b>Elegir Efecto:</b>
    <select id="fx" onchange="fetch('/fx?i='+this.value)">
      <option value="-1">Automatico (Todos los 14)</option>
      <option value="0">1. Fuegos Artificiales</option>
      <option value="1">2. Gran Final (fuegos)</option>
      <option value="2">3. El Grinch</option>
      <option value="3">4. Expreso Polar</option>
      <option value="4">5. Trineo</option>
      <option value="5">6. Medias Navide&ntilde;as</option>
      <option value="6">7. Guirnalda</option>
      <option value="7">8. Regalo Sorpresa</option>
      <option value="8">9. Texto</option>
      <option value="9">10. Nieve Nocturna</option>
      <option value="10">11. Bastones</option>
      <option value="11">12. Persecucion</option>
      <option value="12">13. Papa Noel</option>
      <option value="13">14. OVNI Navide&ntilde;o</option>
      <option value="14">15. Tragamonedas</option>
    </select><br><br>
    <b>Brillo:</b>
    <input type="range" min="5" max="120" value="10" onchange="fetch('/br?v='+this.value)">
    <br><br>
    <b>Velocidad: <span id="spv">100</span> %</b>
    <input type="range" min="25" max="300" step="5" value="100"
           oninput="document.getElementById('spv').textContent=this.value"
           onchange="fetch('/sp?v='+this.value)">
  </div>

<script>
function spin(e){
  if(e) e.preventDefault();
  fetch('/spin');
}
function jump(e){
  if(e) e.preventDefault();
  fetch('/jump');
}
function sendMsg(){
  let m = document.getElementById('msg').value;
  if(m.trim().length>0){
    fetch('/msg?t='+encodeURIComponent(m));
    document.getElementById('msg').value='';
  }
}
</script>
</body>
</html>
)rawliteral";

void redirectToPortal() {
  server.sendHeader("Location", String("http://") + AP_IP.toString() + "/", true);
  server.send(302, "text/plain", "");
}

void setupWeb() {
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(AP_SSID);
  dnsServer.start(53, "*", AP_IP);

  // Chequeos de conectividad de Android, iOS/macOS y Windows: se responde con 302 al portal
  // (cualquier respuesta distinta de la esperada -204, "Success", etc.- dispara el aviso de portal)
  static const char* const PROBES[] = { "/generate_204", "/gen_204", "/hotspot-detect.html",
                                        "/library/test/success.html", "/connecttest.txt", "/ncsi.txt",
                                        "/redirect", "/canonical.html", "/success.txt" };
  for (const char* uri : PROBES) server.on(uri, redirectToPortal);

  server.on("/", []() { server.send_P(200, "text/html", HTML_PAGE); });
  server.onNotFound(redirectToPortal);

  server.on("/jump", []() {
    gameJumpReq = true;
    forcedEffect = IDX_GAME;
    server.send(200, "text/plain", "OK");
  });

  server.on("/spin", []() {
    slotSpinReq = true;
    forcedEffect = IDX_SLOT;
    server.send(200, "text/plain", "OK");
  });

  server.on("/sp", []() {
    if (server.hasArg("v")) speedMul = constrain(server.arg("v").toInt(), 25, 300) / 100.0f;
    server.send(200, "text/plain", "OK");
  });

  server.on("/fire", []() {
    if (forcedEffect == IDX_GAME || forcedEffect == IDX_SLOT) forcedEffect = -1;
    manualFireworkReq++;
    triggerFireworkJump = true;
    server.send(200, "text/plain", "OK");
  });

  server.on("/msg", []() {
    if (server.hasArg("t")) {
      if (forcedEffect == IDX_GAME || forcedEffect == IDX_SLOT) forcedEffect = -1;
      String s = server.arg("t");
      s.toUpperCase();
      strncpy(liveMessage, s.c_str(), sizeof(liveMessage) - 1);
      liveMessage[sizeof(liveMessage) - 1] = '\0';
      triggerLiveMsg = true;
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/fx", []() {
    if (server.hasArg("i")) {
      int val = server.arg("i").toInt();
      forcedEffect = val;
      if (val >= 0 && val < N_EFFECTS) jumpToEffect((uint8_t)val);
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/br", []() {
    if (server.hasArg("v")) {
      globalBrightness = constrain(server.arg("v").toInt(), 5, 150);
      FastLED.setBrightness(globalBrightness);
    }
    server.send(200, "text/plain", "OK");
  });

  server.begin();
}

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MAX_POWER_MA);
  FastLED.setDither(DISABLE_DITHER);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.clear(true);

  random16_set_seed((uint16_t)esp_random());
  random16_add_entropy((uint16_t)esp_random());

  setupWeb();

  curStart = millis();
  lastFrameUs = micros();
  Serial.printf("Efecto: %s | WiFi AP: %s\n", MAPPING_TEST ? "Test de mapeo" : effects[cur].name, AP_SSID);
}

void loop() {
  uint32_t nowUs = micros();
  if (nowUs - lastFrameUs < 1000000UL / FPS) return;
  float dt = (nowUs - lastFrameUs) * 1e-6f;
  lastFrameUs = nowUs;
  if (dt > 0.05f) dt = 0.05f;

  static bool lastBtn = HIGH;
  static uint32_t lastPress = 0;
  bool b = digitalRead(BUTTON_PIN);
  if (lastBtn == HIGH && b == LOW && millis() - lastPress > 250) {
    lastPress = millis();
    forcedEffect = -1;
    startTransition();
  }
  lastBtn = b;

  // Entrada inmediata a un juego si lo piden desde el celular
  if ((forcedEffect == IDX_GAME || forcedEffect == IDX_SLOT) && cur != forcedEffect && !inTrans) {
    jumpToEffect((uint8_t)forcedEffect);
  }

  // Disparadores en vivo desde Wi-Fi
  if (triggerLiveMsg) {
    triggerLiveMsg = false;
    showingCustomMsg = true;
    jumpToEffect(IDX_TEXT);
  } else if (triggerFireworkJump) {
    triggerFireworkJump = false;
    if (cur != IDX_FIREWORKS) jumpToEffect(IDX_FIREWORKS);
  }

  // Avance automatico cuando vence el tiempo del efecto
  if (!inTrans && forcedEffect < 0 && !showingCustomMsg && (millis() - curStart > effects[cur].durMs)) {
    startTransition();
  }

  brightBoost = 1.0f;                     // el tragamonedas lo sube solo mientras muestra un premio

  if (MAPPING_TEST) {
    tgt = bufCur;
    fxMapTest(curInit, 0, dt);
    curInit = false;
    outputFrame(bufCur);
  } else {
    tgt = bufCur;
    float dtc = isGame(cur) ? dt : dt * speedMul;
    curT += dtc;
    effects[cur].fn(curInit, curT, dtc);
    curInit = false;

    if (inTrans) {
      tgt = bufNxt;
      float dtn = isGame(nxt) ? dt : dt * speedMul;
      nxtT += dtn;
      effects[nxt].fn(nxtInit, nxtT, dtn);
      nxtInit = false;
      transT += dt;
      uint8_t a = u8f(smooth01(transT / TRANSITION_S));
      for (uint8_t y = 0; y < MATRIX_H; y++)
        for (uint8_t x = 0; x < MATRIX_W; x++) {
          uint16_t i = y * MATRIX_W + x;
          leds[XY(x, y)] = blend(bufCur[i], bufNxt[i], a);
        }
      if (transT >= TRANSITION_S) {
        CRGB* tmp = bufCur; bufCur = bufNxt; bufNxt = tmp;
        cur = nxt; curStart = nxtStart; curT = nxtT; inTrans = false;
      }
    } else {
      outputFrame(bufCur);
    }
  }

  FastLED.setBrightness((uint8_t)min(255, (int)(globalBrightness * brightBoost + 0.5f)));
  FastLED.show();
  dnsServer.processNextRequest();
  server.handleClient();
}