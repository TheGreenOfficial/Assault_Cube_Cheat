#include <windows.h>
#include <tlhelp32.h>
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>

#pragma comment(lib,"opengl32.lib")
#pragma comment(lib,"gdi32.lib")
#pragma comment(lib,"user32.lib")

#define OFFSET_ENTITYLIST   0x18AC04
#define OFFSET_PLAYERCOUNT  0x18AC0C
#define OFFSET_VIEWMATRIX   0x17DFD0
#define OFFSET_POS          0x28
#define OFFSET_HEALTH       0xEC
#define LOCAL_POS_PTR       0x00A33120
#define AMMO_BASE_OFFSET    0x17F110
#define HEALTH_BASE_OFFSET  0x17E0A8
#define OFFSET_LOCALPLAYER  0x18AC00

typedef struct { float x,y,z; } vec3;
typedef struct { float m[16]; } mat4;

HWND gameWnd, espWnd, guiWnd;
HANDLE hProc;
DWORD pid, base, gPid;
int screenW, screenH;

int ESP_ENABLED = 1;
int AIMBOT_ENABLED = 0;
int SHOW_FOV = 0;
int TELEPORT_CLICKED = 0;
DWORD teleport_timer = 0;

float FOV_SIZE = 150.0f;
float AIM_FOV = 100.0f;
float AIM_OFFSET_Y = 11.7f;

int guiDragging = 0;
POINT dragStart;
POINT guiPos = {100, 100};

vec3 localPlayerPos;

int ammo_clicked = 0;
int health_clicked = 0;
DWORD ammo_timer = 0;
DWORD health_timer = 0;

// Fly hack variables
int FLY_ENABLED = 0;
DWORD gravity_patch_addr = 0;
BYTE original_gravity_bytes[6];
BYTE nop_bytes[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};

// Frozen height adjustment (like Cheat Engine freeze)
float FROZEN_HEIGHT = 4.5f;  // Initial frozen Z position

DWORD get_pid(const char* n) {
    PROCESSENTRY32 p = { sizeof(p) };
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD r = 0;
    while (Process32Next(s, &p))
        if (!lstrcmpiA(p.szExeFile, n)) { r = p.th32ProcessID; break; }
    CloseHandle(s);
    return r;
}

DWORD get_base(DWORD p) {
    MODULEENTRY32 m = { sizeof(m) };
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, p);
    Module32Next(s, &m);
    CloseHandle(s);
    return (DWORD)m.modBaseAddr;
}

BOOL CALLBACK ew(HWND h, LPARAM lParam) {
    DWORD p; GetWindowThreadProcessId(h, &p);
    if (p == gPid) { gameWnd = h; return FALSE; }
    return TRUE;
}

DWORD rpmD(DWORD a) { DWORD v; ReadProcessMemory(hProc, (void*)a, &v, 4, 0); return v; }
int   rpmI(DWORD a) { int v;   ReadProcessMemory(hProc, (void*)a, &v, 4, 0); return v; }
vec3  rpmV(DWORD a) { vec3 v;  ReadProcessMemory(hProc, (void*)a, &v, sizeof(v), 0); return v; }
mat4  rpmM(DWORD a) { mat4 m;  ReadProcessMemory(hProc, (void*)a, &m, sizeof(m), 0); return m; }
void  wpmV(DWORD a, vec3 v) { WriteProcessMemory(hProc, (void*)a, &v, sizeof(v), 0); }
void  wpmI(DWORD a, int v) { WriteProcessMemory(hProc, (void*)a, &v, 4, 0); }
void  wpmF(DWORD a, float v) { WriteProcessMemory(hProc, (void*)a, &v, 4, 0); }
float rpmF(DWORD a) { float v; ReadProcessMemory(hProc, (void*)a, &v, 4, 0); return v; }

vec3 get_local_pos() { return rpmV(LOCAL_POS_PTR); }

int w2s(vec3 p, vec3* o, mat4* m) {
    p.z += 4.8f;
    float cx = p.x * m->m[0] + p.y * m->m[4] + p.z * m->m[8] + m->m[12];
    float cy = p.x * m->m[1] + p.y * m->m[5] + p.z * m->m[9] + m->m[13];
    float cw = p.x * m->m[3] + p.y * m->m[7] + p.z * m->m[11] + m->m[15];
    if (cw < 0.1f) return 0;
    cx /= cw; cy /= cw;
    o->x = (screenW / 2.0f) * (cx + 1.0f);
    o->y = (screenH / 2.0f) * (1.0f - cy);
    return 1;
}

void gl_setup() {
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, screenW, screenH, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glLineWidth(1.5f);
}

void draw_line(float x1, float y1, float x2, float y2) {
    glBegin(GL_LINES);
    glVertex2f(x1, y1);
    glVertex2f(x2, y2);
    glEnd();
}

void draw_box(float x, float y, float w, float h) {
    glBegin(GL_LINE_LOOP);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

void draw_circle(float x, float y, float radius, int segments) {
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segments; i++) {
        float angle = 2.0f * 3.14159f * i / segments;
        glVertex2f(x + cos(angle) * radius, y + sin(angle) * radius);
    }
    glEnd();
}

DWORD find_best_target() {
    DWORD el = rpmD(base + OFFSET_ENTITYLIST);
    int cnt = rpmI(base + OFFSET_PLAYERCOUNT);
    if (!el || cnt < 2) return 0;

    DWORD bestTarget = 0;
    float bestDist = 999999.0f;
    float screenCenterX = screenW / 2.0f;
    float screenCenterY = screenH / 2.0f;

    for (int i = 1; i < cnt; i++) {
        DWORD e = rpmD(el + i * 4);
        if (!e || rpmI(e + OFFSET_HEALTH) <= 0) continue;

        vec3 enemyPos = rpmV(e + OFFSET_POS);
        vec3 screenPos;
        mat4 vm = rpmM(base + OFFSET_VIEWMATRIX);
        
        if (!w2s(enemyPos, &screenPos, &vm)) continue;
        
        float dx = screenPos.x - screenCenterX;
        float dy = screenPos.y - screenCenterY;
        float dist = sqrt(dx*dx + dy*dy);
        
        if (dist < AIM_FOV && dist < bestDist) {
            bestDist = dist;
            bestTarget = e;
        }
    }
    
    return bestTarget;
}

int find_enemy_in_crosshair() {
    DWORD el = rpmD(base + OFFSET_ENTITYLIST);
    int cnt  = rpmI(base + OFFSET_PLAYERCOUNT);
    if(!el || cnt < 2) return -1;

    mat4 vm = rpmM(base + OFFSET_VIEWMATRIX);
    int cx = screenW/2, cy = screenH/2;

    for(int i=1;i<cnt;i++){
        DWORD e = rpmD(el + i*4);
        if(!e || rpmI(e+OFFSET_HEALTH)<=0) continue;

        vec3 pos=rpmV(e+OFFSET_POS);
        vec3 head=pos; head.z+=4.8f;
        vec3 foot=pos; foot.z-=4.8f;
        vec3 shd,sft;

        if(!w2s(head,&shd,&vm) || !w2s(foot,&sft,&vm)) continue;

        float h=sft.y-shd.y, w=h*0.5f;
        if(cx>=shd.x-w/2 && cx<=shd.x+w/2 &&
           cy>=shd.y       && cy<=shd.y+h)
            return i;
    }
    return -1;
}

void teleport_me_to_enemy(int idx) {
    DWORD el = rpmD(base + OFFSET_ENTITYLIST);
    DWORD e  = rpmD(el + idx*4);
    if(!e) return;

    vec3 enemyPos = rpmV(e + OFFSET_POS);
    mat4 vm = rpmM(base + OFFSET_VIEWMATRIX);

    vec3 fwd = { vm.m[2], vm.m[6], vm.m[10] };
    float len = sqrtf(fwd.x*fwd.x + fwd.y*fwd.y + fwd.z*fwd.z);
    if(len < 0.01f) return;
    fwd.x/=len; fwd.y/=len; fwd.z/=len;

    vec3 tp = enemyPos;
    tp.x -= fwd.x * 3.5f;
    tp.y -= fwd.y * 3.5f;
    tp.z += 1.5f;

    DWORD lp = rpmD(base + OFFSET_LOCALPLAYER);
    if(!lp) return;

    wpmV(lp + OFFSET_POS, tp);
}

void teleport_once() {
    if (TELEPORT_CLICKED) {
        int target = find_enemy_in_crosshair();
        if(target != -1) {
            teleport_me_to_enemy(target);
        }
        if (GetTickCount() - teleport_timer > 500) TELEPORT_CLICKED = 0;
    }
}

void aimbot() {
    if (!AIMBOT_ENABLED || GetForegroundWindow() != gameWnd) return;
    
    DWORD target = find_best_target();
    if (!target) return;
    
    vec3 enemyPos = rpmV(target + OFFSET_POS);
    vec3 screenPos;
    mat4 vm = rpmM(base + OFFSET_VIEWMATRIX);
    
    if (!w2s(enemyPos, &screenPos, &vm)) return;

    float aimY = screenPos.y + AIM_OFFSET_Y;
    
    float dx = screenPos.x - (screenW / 2.0f);
    float dy = aimY - (screenH / 2.0f);

    dx *= 0.3f;
    dy *= 0.3f;
    
    INPUT input = {0};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    input.mi.dx = (LONG)dx;
    input.mi.dy = (LONG)dy;
    SendInput(1, &input, sizeof(INPUT));
}

void esp() {
    if (!ESP_ENABLED) return;

    RECT r; GetWindowRect(gameWnd, &r);
    screenW = r.right - r.left;
    screenH = r.bottom - r.top;

    gl_setup();

    if (SHOW_FOV) {
        glColor3f(0.0f, 1.0f, 0.0f);
        draw_circle(screenW / 2.0f, screenH / 2.0f, FOV_SIZE, 32);
    }

    DWORD el = rpmD(base + OFFSET_ENTITYLIST);
    int cnt = rpmI(base + OFFSET_PLAYERCOUNT);
    mat4 vm = rpmM(base + OFFSET_VIEWMATRIX);
    
    if (!el || cnt < 2) return;

    localPlayerPos = get_local_pos();

    float sx = screenW / 2.0f;
    float sy = 0.0f;

    for (int i = 1; i < cnt; i++) {
        DWORD e = rpmD(el + i * 4);
        if (!e || rpmI(e + OFFSET_HEALTH) <= 0) continue;

        vec3 pos = rpmV(e + OFFSET_POS);
        vec3 head, feet;
        
        if (!w2s(pos, &head, &vm)) continue;
        
        vec3 fp = pos; fp.z -= 4.8f;
        if (!w2s(fp, &feet, &vm)) continue;

        float h = feet.y - head.y;
        float w = h * 0.5f;

        float dx = pos.x - localPlayerPos.x;
        float dy = pos.y - localPlayerPos.y;
        float dz = pos.z - localPlayerPos.z;
        float dist = sqrt(dx*dx + dy*dy + dz*dz);
        
        if (dist < 20.0f) glColor3f(1.0f, 0.0f, 0.0f);
        else if (dist < 40.0f) glColor3f(1.0f, 1.0f, 0.0f);
        else glColor3f(0.0f, 1.0f, 0.0f);

        draw_line(sx, sy, head.x, head.y);
        
        draw_box(head.x - w / 2, head.y, w, h);
        
        int health = rpmI(e + OFFSET_HEALTH);
        if (health > 0 && health <= 100) {
            float healthPercent = health / 100.0f;
            glColor3f(1.0f - healthPercent, healthPercent, 0.0f);
            float barWidth = w * healthPercent;
            float barX = head.x - w / 2;
            float barY = head.y - 5.0f;
            
            glBegin(GL_QUADS);
            glVertex2f(barX, barY);
            glVertex2f(barX + barWidth, barY);
            glVertex2f(barX + barWidth, barY + 2.0f);
            glVertex2f(barX, barY + 2.0f);
            glEnd();
        }
    }
}

DWORD resolve_ammo() {
    DWORD addr = base + AMMO_BASE_OFFSET;
    addr = rpmD(addr);
    addr = rpmD(addr + 0x0);
    addr += 0x140;
    return addr;
}

DWORD resolve_health() {
    DWORD addr = base + HEALTH_BASE_OFFSET;
    addr = rpmD(addr);
    addr += 0xEC;
    return addr;
}

DWORD find_gravity_instruction() {
    // Scan for gravity pattern in ac_client.exe
    // Common gravity pattern: "fld dword ptr [XXXX]" or "fmul dword ptr [XXXX]"
    // This is a simplified pattern for AssaultCube
    
    DWORD module_base = base;
    DWORD module_size = 0x100000; // 1MB scan
    
    BYTE gravity_pattern1[] = {0xD9, 0x05}; // fld dword ptr [addr]
    BYTE gravity_pattern2[] = {0xD8, 0x0D}; // fmul dword ptr [addr]
    
    BYTE* buffer = (BYTE*)malloc(module_size);
    if (!buffer) return 0;
    
    ReadProcessMemory(hProc, (void*)module_base, buffer, module_size, NULL);
    
    for (DWORD i = 0; i < module_size - sizeof(gravity_pattern1); i++) {
        if (memcmp(buffer + i, gravity_pattern1, sizeof(gravity_pattern1)) == 0) {
            free(buffer);
            return module_base + i;
        }
    }
    
    free(buffer);
    return 0;
}

void enable_fly_hack() {
    if (!gravity_patch_addr) {
        gravity_patch_addr = find_gravity_instruction();
        if (!gravity_patch_addr) {
            // Don't show error, just use position freezing
            return;
        }
        
        // Read original bytes
        ReadProcessMemory(hProc, (void*)gravity_patch_addr, original_gravity_bytes, 6, NULL);
    }
    
    // Patch with NOPs (disable gravity)
    WriteProcessMemory(hProc, (void*)gravity_patch_addr, nop_bytes, 6, NULL);
}

void disable_fly_hack() {
    if (gravity_patch_addr) {
        // Restore original gravity instruction
        WriteProcessMemory(hProc, (void*)gravity_patch_addr, original_gravity_bytes, 6, NULL);
    }
}

// NEW: Function to adjust frozen height with J/K keys
void adjust_frozen_height() {
    static int lastKeyJState = 0;
    static int lastKeyKState = 0;
    
    // 'J' key = 0x4A, 'K' key = 0x4B
    int currentKeyJState = (GetAsyncKeyState(0x4A) & 0x8000) ? 1 : 0; // J key
    int currentKeyKState = (GetAsyncKeyState(0x4B) & 0x8000) ? 1 : 0; // K key
    
    // Decrease height with 'J' key (go lower)
    if (currentKeyJState && !lastKeyJState) {
        FROZEN_HEIGHT -= 1.0f;  // Decrease by 1 unit
        if (FROZEN_HEIGHT < 0.0f) {
            FROZEN_HEIGHT = 0.0f;  // Don't go below ground
        }
    }
    
    // Increase height with 'K' key (go higher)
    if (currentKeyKState && !lastKeyKState) {
        FROZEN_HEIGHT += 1.0f;  // Increase by 1 unit
    }
    
    lastKeyJState = currentKeyJState;
    lastKeyKState = currentKeyKState;
}

// Freeze player at specific Z position (like Cheat Engine)
void freeze_position_hack() {
    if (!FLY_ENABLED) return;
    
    DWORD local_player = rpmD(base + OFFSET_LOCALPLAYER);
    if (!local_player) return;
    
    // Get current position
    vec3 pos = rpmV(local_player + OFFSET_POS);
    
    // Freeze Z position at FROZEN_HEIGHT
    pos.z = FROZEN_HEIGHT;
    
    // Write frozen position (always, every frame)
    wpmV(local_player + OFFSET_POS, pos);
}

void write_ammo_once() {
    if (!ammo_clicked) return;
    DWORD addr = resolve_ammo();
    if (addr) wpmI(addr, 999999);
    if (GetTickCount() - ammo_timer > 500) ammo_clicked = 0;
}

void write_health_once() {
    if (!health_clicked) return;
    DWORD addr = resolve_health();
    if (addr) wpmI(addr, 999999);
    if (GetTickCount() - health_timer > 500) health_clicked = 0;
}

void draw_button(HDC hdc, int x, int y, int w, int h, const char* text, int enabled) {
    HBRUSH brush = CreateSolidBrush(enabled ? RGB(60, 200, 60) : RGB(80, 80, 80));
    RECT rect = { x, y, x + w, y + h };
    FillRect(hdc, &rect, brush);
    DeleteObject(brush);
    
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(120, 120, 120));
    HPEN oldPen = (HPEN)SelectObject(hdc, borderPen);
    MoveToEx(hdc, x, y, NULL);
    LineTo(hdc, x + w, y);
    LineTo(hdc, x + w, y + h);
    LineTo(hdc, x, y + h);
    LineTo(hdc, x, y);
    SelectObject(hdc, oldPen);
    DeleteObject(borderPen);
    
    SetTextColor(hdc, RGB(255, 255, 255));
    SetBkMode(hdc, TRANSPARENT);
    DrawTextA(hdc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK GuiProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_LBUTTONDOWN: {
        int x = LOWORD(lParam);
        int y = HIWORD(lParam);
        
        if (y < 30) {
            guiDragging = 1;
            GetCursorPos(&dragStart);
            RECT windowRect;
            GetWindowRect(hwnd, &windowRect);
            dragStart.x -= windowRect.left;
            dragStart.y -= windowRect.top;
        }
        
        else if (x >= 20 && x <= 140) {
            if (y >= 50 && y <= 80) ESP_ENABLED = !ESP_ENABLED;
            else if (y >= 90 && y <= 120) AIMBOT_ENABLED = !AIMBOT_ENABLED;
            else if (y >= 130 && y <= 160) SHOW_FOV = !SHOW_FOV;
            else if (y >= 170 && y <= 200) {
                ammo_clicked = 1;
                ammo_timer = GetTickCount();
            }
            else if (y >= 210 && y <= 240) {
                health_clicked = 1;
                health_timer = GetTickCount();
            }
        }
        
        else if (x >= 150 && x <= 270) {
            if (y >= 50 && y <= 80) {
                FOV_SIZE += 10.0f;
                if (FOV_SIZE > 300.0f) FOV_SIZE = 300.0f;
            }
            else if (y >= 90 && y <= 120) {
                FOV_SIZE -= 10.0f;
                if (FOV_SIZE < 50.0f) FOV_SIZE = 50.0f;
            }
            else if (y >= 130 && y <= 160) {
                TELEPORT_CLICKED = 1;
                teleport_timer = GetTickCount();
            }
            else if (y >= 170 && y <= 200) {
              
                FLY_ENABLED = !FLY_ENABLED;
                if (FLY_ENABLED) {
                    enable_fly_hack();
                } else {
                    disable_fly_hack();
                }
            }
            else if (y >= 210 && y <= 240) {
               
                PostQuitMessage(0);
            }
        }
        InvalidateRect(hwnd, NULL, TRUE);
        break;
    }
    
    case WM_LBUTTONUP:
        guiDragging = 0;
        break;
        
    case WM_MOUSEMOVE:
        if (guiDragging) {
            POINT cursorPos;
            GetCursorPos(&cursorPos);
            SetWindowPos(hwnd, NULL, 
                cursorPos.x - dragStart.x, 
                cursorPos.y - dragStart.y,
                0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }
        break;
        
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        
        RECT clientRect;
        GetClientRect(hwnd, &clientRect);
        HBRUSH bgBrush = CreateSolidBrush(RGB(30, 30, 35));
        FillRect(hdc, &clientRect, bgBrush);
        DeleteObject(bgBrush);
        
        RECT titleRect = { 0, 0, clientRect.right, 30 };
        HBRUSH titleBrush = CreateSolidBrush(RGB(40, 40, 45));
        FillRect(hdc, &titleRect, titleBrush);
        DeleteObject(titleBrush);
       
        SetTextColor(hdc, RGB(0, 255, 0));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextA(hdc, "TheGreen x Cheats", -1, &titleRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        
        draw_button(hdc, 20, 50, 120, 30, ESP_ENABLED ? "ESP: ON - F1" : "ESP: OFF - F1", ESP_ENABLED);
        draw_button(hdc, 20, 90, 120, 30, AIMBOT_ENABLED ? "Aimbot: ON - F2" : "Aimbot: OFF - F2", AIMBOT_ENABLED);
        draw_button(hdc, 20, 130, 120, 30, SHOW_FOV ? "FOV Circle: ON" : "FOV Circle: OFF", SHOW_FOV);
        draw_button(hdc, 20, 170, 120, 30, ammo_clicked ? "Ammo: 999M" : "Ammo Hack", ammo_clicked);
        draw_button(hdc, 20, 210, 120, 30, health_clicked ? "Health: 999M" : "Health Hack", health_clicked);
        
        draw_button(hdc, 150, 50, 120, 30, "FOV ++", 1);
        draw_button(hdc, 150, 90, 120, 30, "FOV --", 1);
        draw_button(hdc, 150, 130, 120, 30, TELEPORT_CLICKED ? "Teleporing.." : "Teleport - Caps", TELEPORT_CLICKED);
        draw_button(hdc, 150, 170, 120, 30, FLY_ENABLED ? "Fly: ON - Ctrl[j,k]" : "Fly: OFF - Ctrl[j,k]", FLY_ENABLED);
        draw_button(hdc, 150, 210, 120, 30, "EXIT - F3", 0);
        
        EndPaint(hwnd, &ps);
        break;
    }
    
    case WM_DESTROY:
        if (FLY_ENABLED) {
            disable_fly_hack();
        }
        PostQuitMessage(0);
        break;
        
    default:
        return DefWindowProc(hwnd, msg, wParam, lParam);
    }
    return 0;
}

LRESULT CALLBACK EspProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        
        static HGLRC glContext = NULL;
        if (!glContext) {
            PIXELFORMATDESCRIPTOR pfd = {
                sizeof(pfd), 1,
                PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                PFD_TYPE_RGBA, 32,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                16, 0, 0, PFD_MAIN_PLANE, 0, 0, 0, 0
            };
            int pixelFormat = ChoosePixelFormat(hdc, &pfd);
            SetPixelFormat(hdc, pixelFormat, &pfd);
            glContext = wglCreateContext(hdc);
        }
        
        wglMakeCurrent(hdc, glContext);
        
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        
        esp();
        
        SwapBuffers(hdc);
        wglMakeCurrent(NULL, NULL);
        
        EndPaint(hwnd, &ps);
        break;
    }
    
    default:
        return DefWindowProc(hwnd, msg, wParam, lParam);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    pid = get_pid("ac_client.exe");
    if (!pid) {
        MessageBoxA(NULL, "Game not found!", "Error", MB_OK | MB_ICONERROR);
        return 0;
    }
    
    hProc = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, pid);
    base = get_base(pid);
    gPid = pid;
    EnumWindows(ew, 0);
    
    if (!gameWnd) {
        MessageBoxA(NULL, "Game window not found!", "Error", MB_OK | MB_ICONERROR);
        return 0;
    }
    
    WNDCLASSEXA wcEsp = { sizeof(WNDCLASSEXA) };
    wcEsp.style = CS_HREDRAW | CS_VREDRAW;
    wcEsp.lpfnWndProc = EspProc;
    wcEsp.hInstance = hInstance;
    wcEsp.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcEsp.hbrBackground = (HBRUSH)CreateSolidBrush(RGB(0, 0, 0));
    wcEsp.lpszClassName = "ESPFX";
    RegisterClassExA(&wcEsp);
    
    WNDCLASSEXA wcGui = { sizeof(WNDCLASSEXA) };
    wcGui.style = CS_HREDRAW | CS_VREDRAW;
    wcGui.lpfnWndProc = GuiProc;
    wcGui.hInstance = hInstance;
    wcGui.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcGui.hbrBackground = (HBRUSH)CreateSolidBrush(RGB(30, 30, 35));
    wcGui.lpszClassName = "GUIWINDOW";
    RegisterClassExA(&wcGui);
    
    RECT gameRect;
    GetWindowRect(gameWnd, &gameRect);
    
    espWnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        "ESPFX", "ESP Overlay",
        WS_POPUP,
        gameRect.left, gameRect.top,
        gameRect.right - gameRect.left,
        gameRect.bottom - gameRect.top,
        NULL, NULL, hInstance, NULL
    );
    
    SetLayeredWindowAttributes(espWnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(espWnd, SW_SHOW);
    
    guiWnd = CreateWindowExA(
        WS_EX_TOPMOST,
        "GUIWINDOW", "AC ESP v2.0",
        WS_POPUP | WS_VISIBLE,
        guiPos.x, guiPos.y,
        300, 270,
        NULL, NULL, hInstance, NULL
    );
    
    ShowWindow(guiWnd, SW_SHOW);

    MSG msg = { 0 };
    int lastCaps = 0;
    int lastCtrl = 0;
    
    while (1) {
        if (GetAsyncKeyState(VK_F1) & 1) ESP_ENABLED = !ESP_ENABLED;
        if (GetAsyncKeyState(VK_F2) & 1) AIMBOT_ENABLED = !AIMBOT_ENABLED;
        if (GetAsyncKeyState(VK_F3) & 1) break;
        
      
        if ((GetAsyncKeyState(VK_CONTROL) & 1) && !lastCtrl) {
            FLY_ENABLED = !FLY_ENABLED;
            if (FLY_ENABLED) {
                enable_fly_hack();
            } else {
                disable_fly_hack();
            }
            lastCtrl = 1;
        }
        if (!(GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            lastCtrl = 0;
        }
        
        if ((GetAsyncKeyState(VK_CAPITAL) & 1) && !lastCaps) {
            TELEPORT_CLICKED = 1;
            teleport_timer = GetTickCount();
            lastCaps = 1;
        }
        if (!(GetAsyncKeyState(VK_CAPITAL) & 0x8000)) {
            lastCaps = 0;
        }
      

        if (FLY_ENABLED) {
            adjust_frozen_height();
        }
        
        if (AIMBOT_ENABLED && GetForegroundWindow() == gameWnd) {
            aimbot();
        }
        
      
        if (FLY_ENABLED) {
            freeze_position_hack();
        }
        
        write_ammo_once();
        write_health_once();
        teleport_once();
        
        GetWindowRect(gameWnd, &gameRect);
        SetWindowPos(espWnd, NULL,
            gameRect.left, gameRect.top,
            gameRect.right - gameRect.left,
            gameRect.bottom - gameRect.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        
        InvalidateRect(espWnd, NULL, TRUE);
        InvalidateRect(guiWnd, NULL, TRUE);
        
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        
        Sleep(1);
    }
    
    if (FLY_ENABLED) {
        disable_fly_hack();
    }
    
    DestroyWindow(espWnd);
    DestroyWindow(guiWnd);
    CloseHandle(hProc);
    
    return 0;
}

