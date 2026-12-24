// GTASA Combat v0.3 - GTA SA Android 2.00 (armeabi-v7a), AML
// Belum diuji di perangkat. Semua aksi game dijalankan di thread CGame::Process.
#include <mod/amlmod.h>
#include <android/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

MYMOD(net.custom.gtasa.combat, GTASACombat, 0.3, Custom)

static struct Cfg {
    float ButtonX = 0.944f, ButtonY = 0.76f, ButtonSize = 0.09f, Deadzone = 0.45f, HoldMs = 180,
          DodgeMs = 450, DodgeCooldownMs = 700, BlockMs = 600, ParryMs = 250, BlockDamage = 0.25f,
          CounterMs = 900, CounterDamage = 15, CounterRange = 2.2f, AnimSpeed = 1.0f,
          HookDistance = 1.4f;
} cfg;

static char logPath[256], ifpPath[256];
static void Log(const char* fmt, ...) {
    char b[256]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    __android_log_write(ANDROID_LOG_INFO, "GTASACombat", b);
    if (FILE* f = fopen(logPath, "a")) { fprintf(f, "%s\n", b); fclose(f); }
}

static void LoadConfig() {
    const char* dirs[] = { "/storage/emulated/0/Android_unprotected/data/com.rockstargames.gtasa/mods/",
                           "/storage/emulated/0/Android/data/com.rockstargames.gtasa/mods/",
                           "/storage/emulated/0/AMLMods/com.rockstargames.gtasa/" };
    const struct { const char* k; float* v; } keys[] = {
        #define K(n) { #n, &cfg.n }
        K(ButtonX), K(ButtonY), K(ButtonSize), K(Deadzone), K(HoldMs), K(DodgeMs), K(DodgeCooldownMs),
        K(BlockMs), K(ParryMs), K(BlockDamage), K(CounterMs), K(CounterDamage), K(CounterRange), K(AnimSpeed), K(HookDistance)
        #undef K
    };
    FILE* ini = nullptr; int d = 0; char path[256];
    for (int i = 0; i < 3 && !ini; ++i) {
        snprintf(path, sizeof path, "%scombat.ini", dirs[i]);
        if ((ini = fopen(path, "r"))) d = i;
    }
    for (int i = 0; i < 3 && !ini; ++i) {
        snprintf(path, sizeof path, "%scombat.ifp", dirs[i]);
        if (FILE* f = fopen(path, "rb")) { d = i; fclose(f); break; }
    }
    snprintf(logPath, sizeof logPath, "%scombat.log", dirs[d]);
    snprintf(ifpPath, sizeof ifpPath, "%scombat.ifp", dirs[d]);
    if (FILE* f = fopen(logPath, "w")) fclose(f);
    Log("GTASACombat 0.3, folder: %s", dirs[d]);
    if (!ini) { Log("combat.ini tidak ada, pakai bawaan"); return; }
    char line[128], k[32]; float v;
    while (fgets(line, sizeof line, ini))
        if (sscanf(line, " %31[A-Za-z] = %f", k, &v) == 2)
            for (auto& e : keys) if (!strcmp(e.k, k)) *e.v = v;
    fclose(ini);
}

static void* (*FindPlayerPed)(int);
static void* (*FindPlayerVehicle)(int, bool);
static void* (*BlendHier)(void*, void*, int, float);
static void* (*GetBlock)(const char*);
static void* (*GetHier)(const char*, const void*);
static void* (*StreamOpen)(int, int, const void*);
static int (*StreamClose)(void*, void*);
static void (*LoadStream)(void*, bool, const void*);
static char* (*AssocByName)(int, const char*);
static void (*DrawRect)(const float*, const uint8_t*);
static void (*DamageEvent)(void*, void*, int, int, int, int);
static int (*GetPedRef)(void*);
static void* (*GetPed)(int);
static uint32_t* timeMs;
static uint8_t *userPause, *codePause, *cutscene;
static int* rsGlobal;   // [1] lebar, [2] tinggi

enum { NONE, BLOCK, DODGE };
static volatile int finger = -1, request = 0;   // 1 tap, 2 kiri, 3 kanan, 4 mundur, 5 maju
static volatile bool dragged, holding;
static float startX, startY, knobX, knobY;
static uint32_t downAt, guardStart, guardEnd, cooldownUntil, counterUntil, hitAt, lastBlock, nextBlend;
static int guard, counterRef = -1, staggerRef = -1, hitRef = -1;
static bool disabled, ready, parryOk, parryFx, ifpFailed;

enum { A_BLOCK, A_LEFT, A_RIGHT, A_BACK, A_FWD, A_PARRY, A_PUNCH, A_HOOK, A_STAGGER, A_COUNT };
static const char* const animName[A_COUNT] = {
    "Combat_Block", "Combat_Dodge_Left", "Combat_Dodge_Right", "Combat_Dodge_Back", "Combat_Dodge_Forward",
    "Combat_Parry", "Combat_Counter_Punch", "Combat_Counter_Hook", "Combat_Stagger" };
// anim bergerak meniru flag gerak dari anim bawaan ini; nullptr = tubuh atas, di tempat
static const char* const moveLike[A_COUNT] = {
    nullptr, "FightSh_Left", "FightSh_Left", "FightShF", "FightShF", nullptr, nullptr, "FightShF", "FightShF" };
static int animFlags[A_COUNT];   // 0 = jangan dimainkan

static void FindFlags() {
    for (int i = 0; i < A_COUNT; ++i) {
        const int base = 0x1 | 0x4 | 0x8 | 0x10;   // mulai, hapus otomatis, parsial
        animFlags[i] = moveLike[i] ? 0 : base;
        for (int g = 0; moveLike[i] && AssocByName && g < 54 && !animFlags[i]; ++g)
            if (char* a = AssocByName(g, moveLike[i]))
                animFlags[i] = (*(uint16_t*)(a + 8) & ~(0x2 | 0x20)) | base;   // tanpa loop/sync
        Log("%s flag 0x%x", animName[i], animFlags[i]);
    }
}

// combat.ifp dibaca dari folder mods, tanpa mengubah ped.ifp atau gta3.img
static void* CombatBlock() {
    if (!GetBlock || !GetHier || !BlendHier || !StreamOpen || !StreamClose || !LoadStream) return nullptr;
    void* block = GetBlock("combat");
    if (block || ifpFailed) return block;
    if (FILE* f = fopen(ifpPath, "rb")) {
        fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
        uint8_t* buf = (n > 36 && n < 1000000) ? (uint8_t*)malloc(n) : nullptr;
        if (buf && fread(buf, 1, n, f) == (size_t)n && !memcmp(buf, "ANP3", 4)
            && *(uint32_t*)(buf + 4) + 8 <= (uint32_t)n) {
            struct { void* start; uint32_t length; } mem = { buf, (uint32_t)n };
            if (void* st = StreamOpen(3, 1, &mem)) { LoadStream(st, true, nullptr); StreamClose(st, &mem); }
        }
        free(buf); fclose(f);
    }
    block = GetBlock("combat"); ifpFailed = !block;
    Log(block ? "combat.ifp dimuat" : "combat.ifp GAGAL dimuat: %s", ifpPath);
    return block;
}

static void Play(void* ped, int i) {
    void* clump = *(void**)((char*)ped + 0x18);
    void* block = CombatBlock();
    static bool told[A_COUNT];
    void* hier = (clump && block && animFlags[i]) ? GetHier(animName[i], block) : nullptr;
    if (!told[i]) {
        told[i] = true;
        Log("play %s: clump=%d block=%d flag=0x%x anim=%d", animName[i], !!clump, !!block, animFlags[i], !!hier);
    }
    if (!hier) return;
    if (char* a = (char*)BlendHier(clump, hier, animFlags[i], 8.0f)) {
        *(float*)(a + 0x20) = 0;               // waktu anim dari awal
        *(float*)(a + 0x24) = cfg.AnimSpeed;
    }
}

static const float* Pos(void* e) {
    char* m = *(char**)((char*)e + 0x14);
    return (const float*)(m ? m + 0x30 : (char*)e + 4);
}

static float Distance(void* a, void* b) {
    const float *p = Pos(a), *q = Pos(b);
    float x = p[0] - q[0], y = p[1] - q[1], z = p[2] - q[2];
    return sqrtf(x * x + y * y + z * z);
}

static bool Playable() {
    return !disabled && !*userPause && !*codePause && !(cutscene && *cutscene)
        && FindPlayerPed(0) && !FindPlayerVehicle(0, false);
}

static void StartBlock(void* p, uint32_t now) {
    guard = BLOCK; guardStart = now; guardEnd = now + (uint32_t)cfg.BlockMs;
    parryOk = now - lastBlock > 500;   // anti spam tap
    lastBlock = now; Play(p, A_BLOCK);
}

DECL_HOOKv(TouchEvent, int type, int id, int x, int y) {   // 1 lepas, 2 tekan, 3 geser
    float r = cfg.ButtonSize * rsGlobal[2];
    float dx = x - cfg.ButtonX * rsGlobal[1], dy = y - cfg.ButtonY * rsGlobal[2];
    if (type == 2 && id == finger) finger = -1;
    if (type == 2 && finger < 0 && dx * dx + dy * dy <= r * r && Playable()) {
        finger = id; dragged = holding = false; startX = x; startY = y; knobX = knobY = 0;
        downAt = *timeMs; return;
    }
    if (finger >= 0 && id == finger) {
        float mx = x - startX, my = y - startY, dz = r * cfg.Deadzone;
        if (type == 3) {
            knobX = fmaxf(-1, fminf(1, mx / r)); knobY = fmaxf(-1, fminf(1, my / r));
            if (!dragged && mx * mx + my * my > dz * dz) {
                dragged = true; holding = false;
                request = fabsf(mx) > fabsf(my) ? (mx < 0 ? 2 : 3) : (my > 0 ? 4 : 5);
            }
        }
        if (type == 1) {
            if (!dragged && !holding) request = 1;
            finger = -1; holding = false; knobX = knobY = 0;
        }
        return;   // jari ini tidak diteruskan ke game
    }
    TouchEvent(type, id, x, y);
}

struct DamageCalc { void* damager; float factor; int bodyPart; int weapon; };

DECL_HOOKv(ComputeDamage, DamageCalc* self, void* victim, void* response, bool speak) {
    uint32_t now = *timeMs;
    if (!disabled && guard != NONE && now < guardEnd && victim && victim == FindPlayerPed(0)
        && self->damager && self->damager != victim && (self->weapon == 0 || self->weapon == 1)) {
        bool parry = guard == BLOCK && parryOk && now - guardStart <= (uint32_t)cfg.ParryMs;
        self->factor *= (guard == DODGE || parry) ? 0.0f : cfg.BlockDamage;
        if ((guard == DODGE || parry) && GetPedRef) {
            counterRef = GetPedRef(self->damager);
            counterUntil = now + (uint32_t)cfg.CounterMs;
            if (parry) { staggerRef = counterRef; parryFx = true; }
        }
        Log("%s berhasil", guard == DODGE ? "dodge" : parry ? "parry" : "block");
    }
    ComputeDamage(self, victim, response, speak);
}

DECL_HOOKv(GameProcess) {
    GameProcess();
    void* p = FindPlayerPed(0);
    if (!p || !Playable()) {
        finger = -1; request = 0; holding = false; guard = NONE; parryFx = false;
        counterRef = staggerRef = -1; counterUntil = cooldownUntil = hitAt = lastBlock = 0;
        return;
    }
    if (!ready) {
        ready = true;
        if (aml->GetLib("libsamp.so") || aml->GetLib("libSAMP.so")) {
            disabled = true; Log("SA-MP terdeteksi: mod dimatikan"); return;
        }
        FindFlags(); CombatBlock();
    }
    uint32_t now = *timeMs;
    int req = request; request = 0;
    if (finger >= 0 && !dragged && !holding && now - downAt >= (uint32_t)cfg.HoldMs) {
        holding = true; StartBlock(p, now);
    }
    if (holding && guard == BLOCK) {
        guardEnd = now + 100;
        if (now >= nextBlend) { Play(p, A_BLOCK); nextBlend = now + 200; }
    }
    if (parryFx) { parryFx = false; Play(p, A_PARRY); nextBlend = now + 400; }
    if (req == 1) {
        void* e = (counterRef >= 0 && now < counterUntil && GetPed) ? GetPed(counterRef) : nullptr;
        float dist = e ? Distance(p, e) : 0;
        if (e && dist <= cfg.CounterRange) {
            bool hook = dist > cfg.HookDistance;   // jauh: hook sambil maju
            Play(p, hook ? A_HOOK : A_PUNCH);
            hitRef = counterRef; counterRef = -1; guard = NONE;
            hitAt = now + (uint32_t)((hook ? 500 : 220) / cfg.AnimSpeed);
        } else StartBlock(p, now);
    } else if (req >= 2 && now >= cooldownUntil) {
        guard = DODGE; guardStart = now; guardEnd = now + (uint32_t)cfg.DodgeMs;
        cooldownUntil = now + (uint32_t)cfg.DodgeCooldownMs; Play(p, req - 1);
    }
    if (staggerRef >= 0) {
        if (GetPed) if (void* e = GetPed(staggerRef)) Play(e, A_STAGGER);
        staggerRef = -1;
    }
    if (hitAt && now >= hitAt) {
        hitAt = 0;
        if (GetPed && DamageEvent) if (void* e = GetPed(hitRef)) {
            if (Distance(p, e) <= cfg.CounterRange)
                DamageEvent(e, p, 0, (int)cfg.CounterDamage, 3, 0);
        }
    }
    if (guard != NONE && !holding && now >= guardEnd) guard = NONE;
}

static void Circle(float cx, float cy, float r, const uint8_t* col) {
    for (int i = -4; i < 4; ++i) {
        float m = (i + 0.5f) / 4.0f, w = r * sqrtf(1 - m * m);
        float rect[4] = { cx - w, cy + i * r / 4, cx + w, cy + (i + 1) * r / 4 };
        DrawRect(rect, col);
    }
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    if (!ready || !Playable()) return;
    float r = cfg.ButtonSize * rsGlobal[2], cx = cfg.ButtonX * rsGlobal[1], cy = cfg.ButtonY * rsGlobal[2];
    bool counter = counterRef >= 0 && *timeMs < counterUntil;
    uint8_t base[4] = { 255, 255, 255, 55 }, knob[4] = { 255, 255, 255, 150 };
    if (counter) { knob[1] = 140; knob[2] = 0; }                  // oranye = tap untuk counter
    else if (guard != NONE) { knob[0] = 40; knob[1] = 160; }      // biru = bertahan
    Circle(cx, cy, r, base);
    Circle(cx + knobX * r * 0.6f, cy + knobY * r * 0.6f, r * 0.45f, knob);
}

static bool missing;
static uintptr_t Addr(void* h, const char* name, bool required) {
    uintptr_t a = aml->GetSym(h, name);
    if (!a) { Log("simbol tidak ada: %s", name); if (required) missing = true; }
    return a;
}
#define SYM(var, name, req) *(uintptr_t*)&var = Addr(h, name, req)

extern "C" void OnModLoad() {
    LoadConfig();
    void* h = aml->GetLibHandle("libGTASA.so");
    if (!h) { Log("libGTASA.so tidak ditemukan"); return; }
    SYM(FindPlayerPed, "_Z13FindPlayerPedi", true);
    SYM(FindPlayerVehicle, "_Z17FindPlayerVehicleib", true);
    SYM(timeMs, "_ZN6CTimer22m_snTimeInMillisecondsE", true);
    SYM(userPause, "_ZN6CTimer11m_UserPauseE", true);
    SYM(codePause, "_ZN6CTimer11m_CodePauseE", true);
    SYM(rsGlobal, "RsGlobal", true);
    SYM(DrawRect, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA", true);
    SYM(cutscene, "_ZN12CCutsceneMgr10ms_runningE", false);
    SYM(BlendHier, "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif", false);
    SYM(GetBlock, "_ZN12CAnimManager17GetAnimationBlockEPKc", false);
    SYM(GetHier, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock", false);
    SYM(StreamOpen, "_Z12RwStreamOpen12RwStreamType18RwStreamAccessTypePKv", false);
    SYM(StreamClose, "_Z13RwStreamCloseP8RwStreamPv", false);
    SYM(LoadStream, "_ZN12CAnimManager12LoadAnimFileEP8RwStreambPA32_c", false);
    if (!LoadStream) SYM(LoadStream, "_ZN12CAnimManager12LoadAnimFileEP8RwStreambPA32_Kc", false);
    SYM(AssocByName, "_ZN12CAnimManager18GetAnimAssociationE12AssocGroupIdPKc", false);
    SYM(DamageEvent, "_ZN7CWeapon19GenerateDamageEventEP4CPedP7CEntity11eWeaponTypei14ePedPieceTypesi", false);
    SYM(GetPedRef, "_ZN6CPools9GetPedRefEP4CPed", false);
    SYM(GetPed, "_ZN6CPools6GetPedEi", false);
    uintptr_t process = Addr(h, "_ZN5CGame7ProcessEv", true);
    uintptr_t hud = Addr(h, "_ZN4CHud4DrawEv", true);
    uintptr_t touch = Addr(h, "_Z14AND_TouchEventiiii", true);
    uintptr_t dmg = Addr(h, "_ZN28CPedDamageResponseCalculator21ComputeDamageResponseEP4CPedR18CPedDamageResponseb", true);
    if (missing) { Log("mod dimatikan, tidak ada hook dipasang"); return; }
    HOOK(GameProcess, process);
    HOOK(HudDraw, hud);
    HOOK(TouchEvent, touch);
    HOOK(ComputeDamage, dmg);
    Log("hook terpasang");
}
