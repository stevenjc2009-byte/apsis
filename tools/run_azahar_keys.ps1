# APSIS — launch apsis.3dsx, hold emulator buttons, capture at timed marks, shut down.
#
# Same isolation rules as run_azahar.ps1: a RENAMED COPY of Azahar (azahar_apsis.exe)
# so a parallel session's `taskkill /IM azahar.exe` cannot kill us, and we stop ONLY
# our own PID.
#
# Why this exists: several verify criteria in PLAN.md are "X rises under load", and a
# screenshot of an idle frame cannot prove that. This drives the input for real
# instead of adding a demo mode to the game.
#
# Azahar's default profile maps 3DS buttons to the KEYBOARD (button_a = code:65 'A',
# button_b = code:66 'B'), so keys are synthesised with keybd_event against the
# focused emulator window.
#
# STYLUS / TOUCH tokens (added 2026-08-19), same comma-separated -Steps string:
#   T<x>;<y>   stylus DOWN at 3DS touch coords, or MOVE (drag) if already down.
#              x is 0..319, y is 0..239. SEMICOLON, not comma, separates x and y
#              because -Steps is already comma-split ("T160,120" would silently
#              split into two bogus step tokens) - e.g. "6:T160;120".
#   Tu         stylus UP. Releases whatever the last T<x>;<y> touched.
#   T<x>;<y>><x>;<y>[>...]  a whole DRAG inside ONE step: down on the first point,
#              then a move to each later point, 250 ms apart, with nothing in
#              between. A drag CANNOT be spread across two steps - every step
#              re-focuses the emulator window first and that activation DROPS the
#              emulated stylus. Measured 2026-08-19: a press sent at second 10 was
#              already released by second 11 with no Tu sent (scratchpad/shots72e -
#              the app's own held-indicator dark and its live touch bars at zero),
#              and one frame of that release read px=162 py=0, a torn sample.
#   A malformed or out-of-range touch token is a hard error (exit 7) at parse
#   time, before the emulator is even launched - never a silent no-op.
#
#   Touch is delivered by SendInput (MOUSEEVENTF_MOVE|ABSOLUTE|VIRTUALDESK, then a
#   separate LEFTDOWN/LEFTUP) at the real screen pixel over the Qt<n>QWindowOwnDCIcon
#   child window that Azahar's render surface actually is - found by walking
#   descendants of the emulator's main window, never a hard-coded HWND. Two earlier
#   mechanisms were tried and measured NOT to work first (2026-08-19): PostMessage
#   straight to the child (row 30 never left "nd --" across a full run), then real
#   SetCursorPos+mouse_event at absolute screen coords, the same technique Focus()
#   below uses for keyboard (also never moved row 30, even though WindowFromPoint
#   hit-testing confirmed the click really did land on the correct child, at the
#   correct sub-region, with a valid non-degenerate orbit on the HUD at the time -
#   see the code-vault log for the full elimination chain). SendInput is the last
#   mechanism worth trying before calling this blocked.
#
#   The 3DS-coord -> child-window-pixel mapping is computed at runtime from
#   that child window's REAL client rect (never hard-coded), assuming the
#   default single-screen-above-screen layout: top screen 400x240 above bottom
#   screen 320x240, both scaled to the child's client WIDTH, bottom screen
#   horizontally centred. The computed scale/offsets are printed to the
#   console every run so a human can sanity-check them.
#
# Usage:
#   powershell -NoProfile -File tools/run_azahar_keys.ps1 -Steps "4:none,8:A,12:B,16:AB"
#   powershell -NoProfile -File tools/run_azahar_keys.ps1 -Steps "4:none,6:T160;120,8:T200;120,10:Tu,12:none"

param(
    [string]$Emu    = "",
    [string]$Rom    = "",
    [string]$Steps  = "4:none",
    [string]$OutDir = "",
    [int]   $Tail   = 2,
    [int]   $WinW   = 880,      # logical px — see the Resize comment below
    [int]   $WinH   = 1128,

    # BOOT CHORD (added 2026-08-19). APSIS reads SELECT+X / SELECT+A once, before any
    # scene initialises, so a chord has to already be down when the ROM's first
    # hidScanInput runs. A single timed step cannot do that: keybd_event Down is a
    # one-shot WM_KEYDOWN, Azahar is event-driven, and the window is not focusable for
    # the first ~half second, so a press before that is never seen and a press after it
    # is too late. Measured, three runs (see the code-vault log): T=0 was lost entirely
    # (HUD read "bodies 1 ... [A] 1/1"), T=1 and T=2 arrived but only after boot (HUD
    # read "bodies 2 ... [A] 1/2", i.e. A staged the rocket instead of choosing a scene).
    #
    # So: re-focus and re-press the chord every 120 ms for $BootHoldSec, then LEAVE IT
    # HELD into the step plan. The first step that names different keys releases it.
    # Give the plan's first step a time comfortably past $BootHoldSec.
    [string]$BootHold    = "",
    [int]   $BootHoldSec = 6
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

if (-not $Emu)    { $Emu    = Join-Path $env:APSIS_EMU "azahar_apsis.exe" }
if (-not $Rom)    { $Rom    = Join-Path $root "apsis.3dsx" }
if (-not $OutDir) { $OutDir = Join-Path $env:TEMP "apsis-shots" }

if (-not (Test-Path $Emu)) { Write-Error "emulator not found: $Emu"; exit 2 }
if (-not (Test-Path $Rom)) { Write-Error "rom not found: $Rom"; exit 3 }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
[StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
[StructLayout(LayoutKind.Sequential)]
public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr dwExtraInfo; }
[StructLayout(LayoutKind.Sequential)]
public struct SENDINPUT_DATA { public uint type; public MOUSEINPUT mi; }
public class ApsisKeys {
    [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll", SetLastError=true)] public static extern uint SendInput(uint nInputs, SENDINPUT_DATA[] pInputs, int cbSize);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int idx);

    // --- Stylus/touch ---
    //
    // Two mechanisms were tried and measured NOT to work first (2026-08-19):
    //   1. PostMessage(WM_LBUTTONDOWN/MOUSEMOVE/WM_LBUTTONUP) straight to the child -
    //      row 30 stayed "nd --" through a full run.
    //   2. Real SetCursorPos + mouse_event at absolute screen coords - the exact
    //      mechanism Focus() below uses for keyboard (proven, dated 2026-08-17). Also
    //      never moved row 30, even in a run where the HUD showed a valid,
    //      non-degenerate orbit (trj128) the whole time, and even though a
    //      WindowFromPoint hit-test right before/during the click confirmed it really
    //      did land on the correct child window.
    //
    // What is used now: SendInput with MOUSEEVENTF_MOVE|ABSOLUTE|VIRTUALDESK to
    // position the cursor (normalised 0..65535 over the virtual desktop, per
    // Microsoft's own guidance for reliable absolute placement), then a separate
    // SendInput carrying LEFTDOWN/LEFTUP. This is the modern replacement for
    // mouse_event and was the last mechanism worth trying before calling touch
    // blocked outright.
    public delegate bool EnumChildProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hWndParent, EnumChildProc lpEnumFunc, IntPtr lParam);
    [DllImport("user32.dll")] public static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);

    // There is deliberately NO class-name constant here. A `TouchChildClass` const
    // pinning "Qt6111QWindowOwnDCIcon" used to sit at this line; it was dead (nothing
    // read it) and it was WRONG, because the Qt version is baked into that name and
    // moves with the emulator build. The single source of truth is the
    // ^Qt\d+QWindowOwnDCIcon$ regex in FindTouchChild below. Do not reintroduce a
    // literal: a stale one reads as "the app broke" after an Azahar update.

    // Diagnostic: every child class name seen on the last FindTouchChild call, so a
    // failed lookup can print what WAS there instead of just "not found".
    public static List<string> SeenClasses = new List<string>();
    // Diagnostic: every candidate matching that regex, hwnd + client size, so
    // a wrong pick can be told apart from a genuinely missing window.
    public static List<string> Candidates = new List<string>();
    // Diagnostic (requested 2026-08-19): EVERY descendant, class + client size +
    // visibility, in EnumChildWindows' own traversal order (which follows Z-order for
    // siblings at each level - the closest thing to a real z-order a caller outside the
    // process can read without UI Automation).
    public static List<string> AllDescendants = new List<string>();

    // Qt registers ONE window class per (style, icon-set) combination and reuses it for
    // every window that shares those flags - Azahar has more than one window named
    // "Qt6111QWindowOwnDCIcon" (an internal 128x128 icon/preview surface turned up here
    // first, measured 2026-08-19). Walks every descendant of the emulator's top-level
    // window (EnumChildWindows recurses into grandchildren), collects EVERY window with
    // that class name, and returns the one with the LARGEST client area - the actual
    // render surface, not a same-named icon window. Never assumes a fixed HWND or child
    // index.
    public static IntPtr FindTouchChild(IntPtr top) {
        SeenClasses.Clear();
        Candidates.Clear();
        AllDescendants.Clear();
        IntPtr best = IntPtr.Zero;
        long bestArea = -1;
        EnumChildProc cb = delegate(IntPtr h, IntPtr l) {
            StringBuilder sb = new StringBuilder(256);
            GetClassName(h, sb, sb.Capacity);
            string cls = sb.ToString();
            SeenClasses.Add(cls);
            RECT r;
            int w = 0, hgt = 0;
            if (GetClientRect(h, out r)) { w = r.Right - r.Left; hgt = r.Bottom - r.Top; }
            bool vis = IsWindowVisible(h);
            AllDescendants.Add(string.Format("hwnd={0} vis={1} class={2} client={3}x{4}", h, vis, cls, w, hgt));
            // Qt versions the class suffix: Qt6111... became Qt6110... after an
            // Azahar update (measured 2026-08-22: render child reported class
            // "Qt6110QWindowOwnDCIcon"). Match ANY Qt<digits>QWindowOwnDCIcon and
            // still let the largest-area rule pick the real surface.
            if (System.Text.RegularExpressions.Regex.IsMatch(cls, @"^Qt\d+QWindowOwnDCIcon$")) {
                long area = (long)w * hgt;
                Candidates.Add(string.Format("hwnd={0} client={1}x{2}", h, w, hgt));
                if (area > bestArea) { bestArea = area; best = h; }
            }
            return true;
        };
        EnumChildWindows(top, cb, IntPtr.Zero);
        GC.KeepAlive(cb);
        return best;
    }

    public const uint SI_MOVE = 0x0001, SI_ABSOLUTE = 0x8000, SI_VIRTUALDESK = 0x4000,
                       SI_LEFTDOWN = 0x0002, SI_LEFTUP = 0x0004;
    public const uint INPUT_MOUSE = 0;
    public const int SM_XVIRTUALSCREEN = 76, SM_YVIRTUALSCREEN = 77,
                      SM_CXVIRTUALSCREEN = 78, SM_CYVIRTUALSCREEN = 79;

    // Real input via SendInput, at ABSOLUTE SCREEN pixels (already converted from 3DS
    // touch coords by the caller). Normalises to 0..65535 over the virtual desktop
    // (SM_*VIRTUALSCREEN), which is what MOUSEEVENTF_ABSOLUTE expects for a reliable,
    // monitor-layout-independent placement. Does not require the window to already be
    // foreground - a real click activates whatever it lands on, same as a user's own
    // mouse would.
    private static void SendMouseAbs(int screenX, int screenY, uint extraFlags) {
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        int nx = (int)(((double)(screenX - vx) * 65535) / (double)(vw - 1));
        int ny = (int)(((double)(screenY - vy) * 65535) / (double)(vh - 1));
        SENDINPUT_DATA[] inputs = new SENDINPUT_DATA[1];
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dx = nx;
        inputs[0].mi.dy = ny;
        inputs[0].mi.dwFlags = SI_MOVE | SI_ABSOLUTE | SI_VIRTUALDESK | extraFlags;
        inputs[0].mi.time = 0;
        inputs[0].mi.dwExtraInfo = IntPtr.Zero;
        SendInput(1, inputs, Marshal.SizeOf(typeof(SENDINPUT_DATA)));
    }
    // CRASH FIX (2026-09-07): TouchDown used to fire MOVE and LEFTDOWN as flags on
    // the SAME SendInput call — an instant move+press with nothing to separate it,
    // in time, from Focus()'s own mouse messages just before it. Split into a plain
    // MOVE, a short pause, then a separate DOWN-only SendInput (no ABSOLUTE/MOVE
    // flags on the second call — the cursor is already there) so the two physical
    // actions are unambiguously two distinct, paced events instead of one packet.
    // The game only needs discrete taps, so the extra ~40ms costs nothing.
    public static void TouchDown(int screenX, int screenY) {
        SendMouseAbs(screenX, screenY, 0);
        System.Threading.Thread.Sleep(40);
        SENDINPUT_DATA[] inputs = new SENDINPUT_DATA[1];
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = SI_LEFTDOWN;
        SendInput(1, inputs, Marshal.SizeOf(typeof(SENDINPUT_DATA)));
    }
    public static void TouchMove(int screenX, int screenY) { SendMouseAbs(screenX, screenY, 0); }
    // No coordinates, deliberately. This used to take (screenX, screenY) and the
    // parameters went unread once the crash fix removed the SendMouseAbs that preceded
    // the LEFTUP — a signature that says "release at this point" while the release
    // actually happens wherever the cursor already is, which is the end of the last
    // TouchMove. Callers log their own last position; they do not pass it here.
    public static void TouchUp() {
        System.Threading.Thread.Sleep(40);
        SENDINPUT_DATA[] inputs = new SENDINPUT_DATA[1];
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = SI_LEFTUP;
        SendInput(1, inputs, Marshal.SizeOf(typeof(SENDINPUT_DATA)));
    }

    // Window sizing. Three attempts on 2026-08-18 appeared to fail (a 1222-px-tall
    // request, a width derived back from the desktop height, and SW_MAXIMIZE), and
    // a comment here previously said DO NOT resize. That was wrong: every one of
    // those attempts was judged by a screenshot that was itself cropped, because
    // capture.ps1 ran DPI-unaware on a 125%-scaled display. With that fixed (see
    // rule 3 in capture.ps1) a plain MoveWindow works.
    //
    // This process is deliberately left DPI-UNAWARE, so MoveWindow takes LOGICAL
    // pixels and Windows scales them. The logical desktop here is 2752x1152; the
    // stacked layout needs width + width*240/400 + width*240/320 plus the menu and
    // status bars, so 880x1128 logical fits both screens with room to spare.
    //
    // Writing the size into Azahar's own qt-config.ini instead does NOT work: a
    // hand-built QWidget::saveGeometry blob is rejected by restoreGeometry and the
    // window falls back to its 334x474 minimum. Resize at runtime, don't forge it.
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int ht, bool repaint);

    public static void Resize(IntPtr h, int w, int ht) { MoveWindow(h, 40, 8, w, ht, true); }

    public const uint LEFTDOWN = 0x0002, LEFTUP = 0x0004;
    public const uint KEYUP = 0x0002;
    public static void Down(byte k) { keybd_event(k, 0, 0, UIntPtr.Zero); }
    public static void Up(byte k)   { keybd_event(k, 0, KEYUP, UIntPtr.Zero); }

    // Windows refuses SetForegroundWindow from a background process unless the
    // calling thread has recent input, and a bare call is flaky — on 2026-08-17 a
    // held key silently failed to arrive and the missing load was briefly blamed on
    // the metric being measured instead of on the harness.
    //
    // The fix is a real mouse click INTO THE TOP-SCREEN AREA of the emulator, which
    // both satisfies the foreground rule and gives the render widget keyboard focus.
    //   - Do NOT tap ALT to unlock the foreground: in Qt that activates the menu bar
    //     and every following letter key is eaten as a mnemonic. That "fix" broke
    //     input completely, including a B hold that had previously worked.
    //   - Click at 30% height: comfortably inside the top screen, clear of the menu
    //     bar, and never on the touch-sensitive bottom screen.
    //
    // CRASH FIX (2026-09-07): this used to click UNCONDITIONALLY, every step, up to
    // six real click-down/click-up pairs each time — even when the window already
    // had focus, which is the common case once a run gets going (nothing else on
    // the desktop is taking focus away from it mid-run). Measured: a diagnostic that
    // did ONLY these repeated clicks (scratchpad/diag_focus_only.ps1) survived 90s
    // clean, but the full harness — same clicks PLUS SendInput touch on top — died
    // with Azahar's libstdc++ std::terminate() abort (0x40000015) on the 2nd of 2
    // runs. The clicks and the touch SendInput calls both post real mouse messages
    // into the same Qt event queue; six of one immediately followed by the other is
    // the racy combination. Fix: check GetForegroundWindow() FIRST and only fall
    // back to the click loop if the window genuinely does not have focus. A
    // keyboard-only step, or any step after the first once the window is already
    // foreground, now sends ZERO synthetic mouse clicks.
    public static bool LastFocusClicked = false;
    public static bool Focus(IntPtr h) {
        LastFocusClicked = false;
        if (GetForegroundWindow() == h) { return true; }
        RECT r; if (!GetWindowRect(h, out r)) return false;
        POINT old; GetCursorPos(out old);
        int x = (r.Left + r.Right) / 2;
        int y = r.Top + (int)((r.Bottom - r.Top) * 0.30);
        LastFocusClicked = true;
        for (int i = 0; i < 6; i++) {
            SetCursorPos(x, y);
            mouse_event(LEFTDOWN, 0, 0, 0, UIntPtr.Zero);
            System.Threading.Thread.Sleep(60);
            mouse_event(LEFTUP, 0, 0, 0, UIntPtr.Zero);
            SetForegroundWindow(h);
            System.Threading.Thread.Sleep(200);
            if (GetForegroundWindow() == h) { SetCursorPos(old.X, old.Y); return true; }
        }
        SetCursorPos(old.X, old.Y);
        return false;
    }
}
"@

# One CHARACTER per 3DS button, because a step's key list is split character by
# character below. The codes are Azahar's own mapping, read out of
# user/config/qt-config.ini rather than assumed: button_l is code 81 ('Q') and
# button_r is code 69 ('E'), NOT the letters L and R. The circle pad is
# analog_from_button on the arrow keys.
$VK = @{
    "A" = [byte]65;   "B" = [byte]66;   "X" = [byte]88;   "Y" = [byte]89
    "L" = [byte]81;   "R" = [byte]69                       # shoulder buttons — 3.6 zoom
    "<" = [byte]0x25; "^" = [byte]0x26                     # circle pad, via the arrows
    ">" = [byte]0x27; "v" = [byte]0x28
    # The D-PAD, which is neither the circle pad nor the arrow keys. Azahar maps dpad up to
    # code 73 ('I') and dpad down to code 75 ('K') — read out of qt-config.ini, same rule as
    # the shoulder buttons above. 4.4 puts the throttle here.
    "i" = [byte]73;   "k" = [byte]75
    # 5.5 puts STEERING on the D-pad's other axis: left is code 74 ('J') and right is 76
    # ('L'), again read out of qt-config.ini. They are spelled "[" and "]" here and NOT
    # "j"/"l", because this hashtable is CASE-INSENSITIVE and "l" would collide with the "L"
    # shoulder button above — a steer step would silently zoom instead.
    "[" = [byte]74;   "]" = [byte]76
    # 6.4 puts TIME WARP on SELECT (up) and B (down). qt-config.ini spells select as
    # "code:16777301", which is Qt::Key_Menu (0x01000000 + 0x55) — the Windows Applications
    # key, VK_APPS 0x5D. Read out of the config like every other code here, not assumed.
    # Spelled "s" because the hashtable is case-insensitive and every other letter that
    # could stand for select is already taken.
    "s" = [byte]0x5D
    # START, which is how main.c leaves its scene loop (source/main.c:219) and therefore the
    # ONLY way to make worldExit run and write 8.6's save. qt-config.ini spells it
    # "code:16777249", which is Qt::Key_Control (0x01000000 + 0x21) — the CTRL key,
    # VK_CONTROL 0x11. Read out of the config like every other code here, not assumed.
    # Spelled "c" because "s" is already SELECT and this table is case-insensitive.
    "c" = [byte]0x11
}

$plan = @()
foreach ($s in $Steps.Split(",")) {
    $bits = $s.Split(":")
    if ($bits.Count -ne 2) {
        Write-Error "malformed step '$s' - expected <seconds>:<keys>"; exit 7
    }
    $t = [int]$bits[0].Trim()
    $keys = $bits[1].Trim()

    # Touch tokens: "T<x>;<y>" (down/move) or "Tu" (up). Validated NOW, before the
    # emulator ever launches, so a bad token fails loudly instead of silently doing
    # nothing three seconds into a run.
    $isTouch = $false; $isTouchUp = $false; $tx = 0; $ty = 0; $pts = @()
    if ($keys -match '^(?i)Tu$') {
        $isTouch = $true; $isTouchUp = $true
    } elseif ($keys.Length -gt 0 -and ($keys[0] -eq 'T' -or $keys[0] -eq 't')) {
        # One or more points with ">" between them: "T160;222" is a press, and
        # "T160;222>160;144" is a press followed by a drag to the second point, all inside
        # this one step. A drag CANNOT be spread across two steps - every step re-focuses
        # the emulator window first, and that activation drops the emulated stylus.
        # Measured 2026-08-19: a press at second 10 was already released by second 11 with
        # no Tu sent (scratchpad/shots72e, the app's held indicator dark and its live touch
        # bars at zero), and one frame of that release read px=162 py=0.
        if ($keys -match '^(?i)T\d{1,3};\d{1,3}(>\d{1,3};\d{1,3})*$') {
            foreach ($p in $keys.Substring(1).Split(">")) {
                $xy = $p.Split(";")
                $px = [int]$xy[0]; $py = [int]$xy[1]
                if ($px -lt 0 -or $px -gt 319 -or $py -lt 0 -or $py -gt 239) {
                    Write-Error "touch step '$s' out of range - x must be 0..319, y must be 0..239 (got $px,$py)"
                    exit 7
                }
                $pts += ,@($px, $py)
            }
            $tx = $pts[0][0]; $ty = $pts[0][1]
            $isTouch = $true
        } else {
            Write-Error "malformed touch token '$keys' in step '$s' - expected T<x>;<y> (e.g. T160;120), T<x>;<y>><x>;<y> to drag, or Tu to release"
            exit 7
        }
    }

    $plan += [pscustomobject]@{ T = $t; Keys = $keys; IsTouch = $isTouch; IsTouchUp = $isTouchUp; TX = $tx; TY = $ty; Points = $pts }
}
$plan = $plan | Sort-Object T

$proc = Start-Process -FilePath $Emu -ArgumentList "`"$Rom`"" -PassThru
Write-Output "launched pid=$($proc.Id) rom=$Rom"

# Give the window a size that fits both screens before anything is captured.
#
# $mainHwnd CACHES the top-level window the moment it first exists. Do not read
# $proc.MainWindowHandle again once this is set: measured 2026-08-23, after a touch step
# the property comes back EMPTY (not IntPtr.Zero), and `-ne 0` is true for empty, so the
# next Focus() call threw MethodArgumentConversionInvalidCastArgument and killed the run.
# The window itself is alive the whole time - only .NET's cached view of it goes stale -
# so the handle from boot stays valid for the run's lifetime.
$mainHwnd = [IntPtr]::Zero
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 250
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne 0) {
        $mainHwnd = $proc.MainWindowHandle
        [void][ApsisKeys]::Resize($mainHwnd, $WinW, $WinH)
        Write-Output "sized window to ${WinW}x${WinH} logical px (hwnd=$mainHwnd)"
        break
    }
}

# -BootHold: hold a chord ACROSS THE ROM'S FIRST FRAME, for main.c's boot-scene choice.
#
# WHY THE ORDINARY STEP LIST CANNOT DO THIS. A step presses its keys once, with
# keybd_event, at a moment computed from the step's own timestamp. That is a single
# WM_KEYDOWN: if the emulator window is not focused at that instant the event goes
# somewhere else and the key is never seen at all, and if it lands after the ROM has
# already run its one hidScanInput the chord is simply too late. Measured 2026-08-19 on
# this machine: a step at T=0 fired at roughly 0.5 s and was lost entirely (the run
# showed `bodies 1`, so not even the A ever arrived), while a step at T=1 fired at
# roughly 1.3 s, arrived — it staged the rocket — and was still too late, because the
# scene had already been chosen. The usable window is under a second wide and it is not
# in the same place twice.
#
# So this presses REPEATEDLY instead of once, re-focusing each time, from as early as the
# window exists until `BootHoldSec` has elapsed. Repeated WM_KEYDOWNs are harmless — Qt
# treats the key as held from the first one it receives until the matching keyup — so the
# only thing that changes is the number of chances to be the one that lands.
#
# The keys are left DOWN afterwards and seeded into $held, so the first real step releases
# them exactly as if it had pressed them itself.
$bootHeld = @()
if ($BootHold -ne "") {
    foreach ($c in $BootHold.ToCharArray()) {
        if (-not $VK.ContainsKey([string]$c)) {
            Write-Output "ERROR: -BootHold contains unknown key '$c'"
            exit 8
        }
    }
    $deadline = (Get-Date).AddSeconds($BootHoldSec)
    $presses  = 0
    while ((Get-Date) -lt $deadline) {
        $proc.Refresh()
        if ($proc.HasExited) { break }
        if ($proc.MainWindowHandle -ne 0) {
            [void][ApsisKeys]::Focus($proc.MainWindowHandle)
            foreach ($c in $BootHold.ToCharArray()) { [ApsisKeys]::Down($VK[[string]$c]) }
            $presses++
        }
        Start-Sleep -Milliseconds 120
    }
    foreach ($c in $BootHold.ToCharArray()) { $bootHeld += [string]$c }
    Write-Output "boot chord '$BootHold' pressed $presses times over ${BootHoldSec}s, still held"
}

# Touch-child lookup + coordinate mapping, only if the step list actually uses it -
# no point launching a window search for a keyboard-only run.
#
# Coordinates are computed in ABSOLUTE SCREEN pixels, not window-client pixels, because
# touch is delivered via real SetCursorPos + mouse_event (see ApsisKeys.TouchDown/Move/
# Up above) - the same mechanism Focus() already uses. PostMessage-to-child-window was
# tried first and measured not to reach the game at all (row 30 stayed "nd --" through a
# full DOWN/MOVE/UP sequence); real input is what actually works.
$needsTouch = @($plan | Where-Object { $_.IsTouch }).Count -gt 0
$touchHwnd = [IntPtr]::Zero
$touchScale = 0.0
$touchOriginX = 0.0   # screen X that corresponds to 3DS touch coord (0,0)
$touchOriginY = 0.0   # screen Y that corresponds to 3DS touch coord (0,0)
$origCursor = New-Object POINT
if ($needsTouch) {
    [void][ApsisKeys]::GetCursorPos([ref]$origCursor)

    # Azahar reuses the SAME class name (Qt<n>QWindowOwnDCIcon) for more than
    # one window - a tiny 128x128 icon/preview surface exists under that class from
    # the moment the process starts, and the real render surface (measured ~865x1024
    # before this script's own resize, larger after it) is created a little later.
    # FindTouchChild already prefers the largest same-named candidate, but if the real
    # surface hasn't been created yet the ONLY candidate IS the small one - so keep
    # polling until a candidate clears a "this is not an icon" size floor, not just
    # until any match appears.
    $sizeFloor = 200
    $tw = 0; $th = 0
    for ($i = 0; $i -lt 40; $i++) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne 0) {
            $cand = [ApsisKeys]::FindTouchChild($proc.MainWindowHandle)
            if ($cand -ne [IntPtr]::Zero) {
                $tRect = New-Object RECT
                [void][ApsisKeys]::GetClientRect($cand, [ref]$tRect)
                $cw = $tRect.Right - $tRect.Left
                $ch = $tRect.Bottom - $tRect.Top
                if ($cw -gt $sizeFloor -and $ch -gt $sizeFloor) {
                    $touchHwnd = $cand; $tw = $cw; $th = $ch; break
                }
            }
        }
        Start-Sleep -Milliseconds 250
    }
    Write-Output ("touch: Qt<n>QWindowOwnDCIcon candidates: " + ([ApsisKeys]::Candidates -join " | "))
    Write-Output ("touch: ALL descendants (class, client size, visibility, traversal/z order): ")
    foreach ($d in [ApsisKeys]::AllDescendants) { Write-Output "  $d" }
    if ($touchHwnd -eq [IntPtr]::Zero) {
        Write-Output "WARNING: Qt<n>QWindowOwnDCIcon child window (bigger than ${sizeFloor}px) not found - touch steps will be skipped"
        Write-Output ("child classes seen: " + ([ApsisKeys]::SeenClasses -join ", "))
    } else {
        if ($tw -le 0 -or $th -le 0) {
            Write-Output "WARNING: touch child client rect is empty (${tw}x${th}) - touch steps will be skipped"
            $touchHwnd = [IntPtr]::Zero
        } else {
            $wRect = New-Object RECT
            [void][ApsisKeys]::GetWindowRect($touchHwnd, [ref]$wRect)
            # Default layout: top screen (400x240) above bottom screen (320x240), both
            # scaled to the child's client WIDTH, bottom screen horizontally centred.
            $touchScale  = $tw / 400.0
            $topH        = 240.0 * $touchScale
            $botW        = 320.0 * $touchScale
            $xOff        = ($tw - $botW) / 2.0
            $touchOriginX = $wRect.Left + $xOff
            $touchOriginY = $wRect.Top + $topH
            Write-Output ("touch: hwnd=$touchHwnd client={0}x{1} scale={2:N4} bottomScreen x-offset={3:N1} y-offset={4:N1} bottomWidth={5:N1} origin=({6:N1},{7:N1})" `
                -f $tw, $th, $touchScale, $xOff, $topH, $botW, $touchOriginX, $touchOriginY)
            Write-Output ("touch: child screen rect L={0} T={1} R={2} B={3}" -f $wRect.Left, $wRect.Top, $wRect.Right, $wRect.Bottom)
        }
    }
}

# Seeded with the boot chord (empty unless -BootHold was given) so the first step's
# release loop lets those keys go — the chord is held across boot, not forever.
$held = $bootHeld
$elapsed = 0
$touchDown = $false
$lastTX = 0
$lastTY = 0
foreach ($step in $plan) {
    if ($proc.HasExited) { Write-Output "EXITED EARLY code=$($proc.ExitCode)"; break }

    # Release whatever was held, then press what this step wants, then let the app
    # see it for a moment before the shutter.
    foreach ($k in $held) { [ApsisKeys]::Up($VK[$k]) }
    $held = @()

    Start-Sleep -Seconds ([Math]::Max(0, $step.T - $elapsed - 1))

    $proc.Refresh()
    if ($mainHwnd -ne [IntPtr]::Zero) {
        if (-not [ApsisKeys]::Focus($mainHwnd)) {
            Write-Output "WARNING: could not focus emulator for step $($step.T):$($step.Keys) - keys will not arrive"
        }
    } else {
        # Focus() is the ONLY writer of LastFocusClicked, so skipping it leaves whatever
        # the PREVIOUS step set — and the drain guard below reads it. Clear it here so a
        # step that never focused cannot inherit a stale true (a needless 400 ms) or, worse,
        # a stale false that skips the drain the crash fix exists to provide.
        [ApsisKeys]::LastFocusClicked = $false
    }
    Start-Sleep -Milliseconds 300

    # CRASH FIX (2026-09-07): if Focus() just had to fall back to its real-click
    # loop (window was not already foreground), give Qt extra time to fully drain
    # those synthetic mouse messages BEFORE any SendInput touch follows them - the
    # two interleaving back-to-back was the measured trigger for Azahar's
    # libstdc++ std::terminate() abort. Keyboard-only steps and steps where the
    # window was already focused (the common case, mid-run) pay nothing extra.
    if ($step.IsTouch -and [ApsisKeys]::LastFocusClicked) {
        Start-Sleep -Milliseconds 400
    }

    if ($step.IsTouch) {
        if ($touchHwnd -eq [IntPtr]::Zero) {
            Write-Output "WARNING: no touch child window - skipping step $($step.T):$($step.Keys)"
        } elseif ($step.IsTouchUp) {
            [ApsisKeys]::TouchUp()
            Write-Output "touch UP at screen ($lastTX,$lastTY)"
            $touchDown = $false
        } else {
            # Every point of this token, back to back and with no Focus() between them, so
            # a multi-point token is one uninterrupted drag. 250 ms per hop is ~15 frames,
            # long enough for the app to see the new position on several frames.
            foreach ($p in $step.Points) {
                $sx = [int]($touchOriginX + $p[0] * $touchScale)
                $sy = [int]($touchOriginY + $p[1] * $touchScale)
                if ($touchDown) {
                    [ApsisKeys]::TouchMove($sx, $sy)
                    Write-Output "touch MOVE to 3ds($($p[0]),$($p[1])) -> screen($sx,$sy)"
                } else {
                    [ApsisKeys]::TouchDown($sx, $sy)
                    Write-Output "touch DOWN at 3ds($($p[0]),$($p[1])) -> screen($sx,$sy)"
                    $touchDown = $true
                }
                $lastTX = $sx; $lastTY = $sy
                if ($step.Points.Count -gt 1) { Start-Sleep -Milliseconds 250 }
            }
        }
    } elseif ($step.Keys -ne "none") {
        foreach ($c in $step.Keys.ToCharArray()) {
            $k = [string]$c
            [ApsisKeys]::Down($VK[$k])
            $held += $k
        }
    }

    Start-Sleep -Milliseconds 700
    $elapsed = $step.T

    # The circle-pad keys are named '<' '>' '^' 'v', and '<' and '>' are illegal in a
    # Windows filename — Bitmap.Save throws "Illegal characters in path", the shot is
    # lost, and the run carries on looking healthy. Spell them out instead.
    # 5.5's D-pad steer keys are "[" and "]", which ARE legal in a filename but are
    # PowerShell wildcard characters — a later Test-Path or Get-ChildItem on the shot would
    # quietly match nothing. Spelled out for the same reason as the arrows above.
    $tag = $step.Keys.Replace("<", "left").Replace(">", "right").Replace("^", "up")
    $tag = $tag.Replace("[", "dleft").Replace("]", "dright")
    $out = Join-Path $OutDir ("t{0:d3}_{1}.png" -f $step.T, $tag)
    # -WindowStyle Hidden: a visible console would steal focus from the emulator and
    # drop whatever key is being held for the next step.
    & powershell -NoProfile -WindowStyle Hidden -File (Join-Path $root "tools\capture.ps1") -ProcId $proc.Id -Out $out
}

foreach ($k in $held) { [ApsisKeys]::Up($VK[$k]) }
if ($touchDown -and $touchHwnd -ne [IntPtr]::Zero) {
    [ApsisKeys]::TouchUp()
    Write-Output "final cleanup: released stylus at screen ($lastTX,$lastTY)"
}
if ($needsTouch) {
    # Real input moves the actual OS cursor (see ApsisKeys.TouchDown/Move/Up) - put it
    # back where the user had it rather than leaving it parked on the emulator.
    [void][ApsisKeys]::SetCursorPos($origCursor.X, $origCursor.Y)
}

# Console-mode guard. APSIS targets the Old 3DS, and Azahar prints the setting it
# actually resolved into its own log. A portable user/ directory next to the exe
# keeps that config away from the parallel Blocksmith session, but if isolation ever
# breaks this is the line that catches it — a New 3DS run would report roughly twice
# the CPU the target console has, and a NO-GO would read as a GO.
$logPath = Join-Path (Split-Path -Parent $Emu) "user\log\azahar_log.txt"
if (-not (Test-Path $logPath)) {
    $logPath = Join-Path $env:APPDATA "Azahar\log\azahar_log.txt"
}
if (Test-Path $logPath) {
    $mode = Select-String -Path $logPath -Pattern "System_IsNew3ds" | Select-Object -Last 1
    if ($mode -match "true") {
        Write-Output "WARNING: emulator ran as a NEW 3DS - every timing in this run is wrong for the target console"
    } elseif ($mode -match "false") {
        Write-Output "console: Old 3DS (verified from $logPath)"
    } else {
        Write-Output "WARNING: could not determine console mode from $logPath"
    }
} else {
    Write-Output "WARNING: no Azahar log found - console mode unverified"
}

if (-not $proc.HasExited) {
    Start-Sleep -Seconds $Tail
    Stop-Process -Id $proc.Id -Force        # our PID only, never -Name
    Write-Output "stopped pid=$($proc.Id)"
} else {
    Write-Output "process exited on its own, code=$($proc.ExitCode)"
}
Write-Output "shots in $OutDir"
