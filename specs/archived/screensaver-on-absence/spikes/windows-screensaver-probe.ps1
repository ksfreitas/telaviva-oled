<#
.SYNOPSIS
    Phase 0 spike T001: probes how Windows starts the screensaver and whether
    SPI_GETSCREENSAVERRUNNING reports it as running.

.DESCRIPTION
    Throw-away diagnostic for specs/screensaver-on-absence (plan.md, T001).
    It is READ ONLY: it reads HKCU:\Control Panel\Desktop and never writes the
    registry or any system setting. Its only side effects are the screensaver it
    starts on purpose and the processes it starts.

    Modes:
      own      Creates a hidden window owned by this script and posts
               WM_SYSCOMMAND/SC_SCREENSAVE to it, so DefWindowProc handles it.
      desktop  Posts WM_SYSCOMMAND/SC_SCREENSAVE to the desktop window.
      blank    Starts scrnsave.scr /s and keeps the process object.

    In every mode the script prints the registry values, starts the screensaver,
    then prints one line every 250 ms for 10 s with SPI_GETSCREENSAVERRUNNING and,
    in blank mode, whether the saver process is still alive. A one-line summary
    follows.

    The screensaver appears on your screen. Move the mouse or press a key to end it.
    The script does not stop the screensaver itself.

    Run one mode at a time. Record the output in
    specs/screensaver-on-absence/validation-phase0.md.

.PARAMETER Mode
    own, desktop or blank. Mandatory.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\windows-screensaver-probe.ps1 -Mode own

.NOTES
    Target: Windows PowerShell 5.1 on Windows 11. Uses user32 calls through Add-Type
    P/Invoke. No network access.
#>
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('own', 'desktop', 'blank')]
    [string]$Mode
)

$ErrorActionPreference = 'Stop'

# Win32 declarations (user32.dll). Constant values come from WinUser.h.
$probeSource = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class TelaVivaScreensaverProbe
{
    public const uint WM_SYSCOMMAND = 0x0112;
    public const int SC_SCREENSAVE = 0xF140;
    public const uint SPI_GETSCREENSAVERRUNNING = 0x0072;
    public const uint WS_POPUP = 0x80000000;
    public const uint WS_EX_TOOLWINDOW = 0x00000080;
    public const uint PM_REMOVE = 0x0001;

    [StructLayout(LayoutKind.Sequential)]
    public struct MSG
    {
        public IntPtr hwnd;
        public uint message;
        public IntPtr wParam;
        public IntPtr lParam;
        public uint time;
        public int ptX;
        public int ptY;
    }

    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern IntPtr CreateWindowEx(uint dwExStyle, string lpClassName, string lpWindowName, uint dwStyle, int x, int y, int nWidth, int nHeight, IntPtr hWndParent, IntPtr hMenu, IntPtr hInstance, IntPtr lpParam);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool DestroyWindow(IntPtr hWnd);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern IntPtr GetDesktopWindow();

    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool SystemParametersInfo(uint uiAction, uint uiParam, ref bool pvParam, uint fWinIni);

    [DllImport("user32.dll")]
    private static extern bool PeekMessage(out MSG lpMsg, IntPtr hWnd, uint wMsgFilterMin, uint wMsgFilterMax, uint wRemoveMsg);

    [DllImport("user32.dll")]
    private static extern bool TranslateMessage(ref MSG lpMsg);

    [DllImport("user32.dll")]
    private static extern IntPtr DispatchMessage(ref MSG lpMsg);

    // Hidden STATIC window (no WS_VISIBLE), created on this thread so its messages are pumped below.
    public static IntPtr CreateHiddenWindow()
    {
        IntPtr hwnd = CreateWindowEx(WS_EX_TOOLWINDOW, "STATIC", "TelaVivaScreensaverProbe", WS_POPUP, 0, 0, 0, 0, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        if (hwnd == IntPtr.Zero)
        {
            throw new Win32Exception(Marshal.GetLastWin32Error());
        }
        return hwnd;
    }

    public static void DestroyHiddenWindow(IntPtr hwnd)
    {
        DestroyWindow(hwnd);
    }

    public static IntPtr DesktopWindow()
    {
        return GetDesktopWindow();
    }

    // Posts WM_SYSCOMMAND with SC_SCREENSAVE; DefWindowProc turns it into a screensaver request.
    public static void PostScreensaverCommand(IntPtr hwnd)
    {
        if (!PostMessage(hwnd, WM_SYSCOMMAND, new IntPtr(SC_SCREENSAVE), IntPtr.Zero))
        {
            throw new Win32Exception(Marshal.GetLastWin32Error());
        }
    }

    // Returns 1 when SPI_GETSCREENSAVERRUNNING is TRUE, 0 when FALSE, -1 when the call fails.
    public static int ScreensaverRunningState()
    {
        bool running = false;
        if (!SystemParametersInfo(SPI_GETSCREENSAVERRUNNING, 0, ref running, 0))
        {
            return -1;
        }
        return running ? 1 : 0;
    }

    // Drains this thread's message queue so messages posted to the hidden window reach its window procedure.
    public static void PumpMessages()
    {
        MSG msg;
        while (PeekMessage(out msg, IntPtr.Zero, 0, 0, PM_REMOVE))
        {
            TranslateMessage(ref msg);
            DispatchMessage(ref msg);
        }
    }
}
'@
Add-Type -TypeDefinition $probeSource -Language CSharp

$screensaverPath = Join-Path -Path $env:SystemRoot -ChildPath 'System32\scrnsave.scr'

Write-Output "== Windows screensaver probe (T001), mode: $Mode =="
Write-Output ("Started: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))

# a. Registry values and the saver file. Read only: no Set-ItemProperty, New-ItemProperty or reg.exe write.
Write-Output ''
Write-Output 'Registry (HKCU:\Control Panel\Desktop, read only):'
$desktopValues = Get-ItemProperty -Path 'HKCU:\Control Panel\Desktop' -ErrorAction SilentlyContinue
foreach ($valueName in @('SCRNSAVE.EXE', 'ScreenSaveActive', 'ScreenSaverIsSecure', 'ScreenSaveTimeOut')) {
    $shown = '<not set>'
    if ($null -ne $desktopValues) {
        $property = $desktopValues.PSObject.Properties[$valueName]
        if ($null -ne $property) { $shown = $property.Value }
    }
    Write-Output ("  {0} = {1}" -f $valueName, $shown)
}
Write-Output ("  {0} exists: {1}" -f $screensaverPath, (Test-Path -LiteralPath $screensaverPath))

$windowHandle = [IntPtr]::Zero
$saverProcess = $null
$stopwatch = $null
$firstTrueMs = $null
$endedMs = $null

try {
    # b, c, d. Start the screensaver in the selected mode. The stopwatch starts just before the request.
    switch ($Mode) {
        'own' {
            # b. Hidden window owned by this script; the post reaches DefWindowProc through its message loop.
            $windowHandle = [TelaVivaScreensaverProbe]::CreateHiddenWindow()
            Write-Output ("Mode own: hidden window handle 0x{0:X} created" -f $windowHandle.ToInt64())
            $stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
            [TelaVivaScreensaverProbe]::PostScreensaverCommand($windowHandle)
        }
        'desktop' {
            # c. The desktop window receives the same posted command.
            Write-Output 'Mode desktop: posting WM_SYSCOMMAND/SC_SCREENSAVE to the desktop window'
            $stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
            [TelaVivaScreensaverProbe]::PostScreensaverCommand([TelaVivaScreensaverProbe]::DesktopWindow())
        }
        'blank' {
            # d. Start the saver executable directly and keep the process object.
            Write-Output 'Mode blank: starting scrnsave.scr /s'
            $stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
            $saverProcess = Start-Process -PassThru -FilePath "$env:SystemRoot\System32\scrnsave.scr" -ArgumentList '/s'
            Write-Output ("  saver process id {0}" -f $saverProcess.Id)
        }
    }

    # e. One line every 250 ms for 10 s.
    Write-Output ''
    Write-Output 'Polling for 10 s, one line every 250 ms:'
    while ($stopwatch.ElapsedMilliseconds -lt 10000) {
        [TelaVivaScreensaverProbe]::PumpMessages()
        $elapsed = $stopwatch.ElapsedMilliseconds
        $state = [TelaVivaScreensaverProbe]::ScreensaverRunningState()

        if ($state -eq 1) {
            $stateText = 'true'
        } elseif ($state -eq 0) {
            $stateText = 'false'
        } else {
            $stateText = 'call failed'
        }

        if ($state -eq 1 -and $null -eq $firstTrueMs) { $firstTrueMs = $elapsed }

        $line = '{0,6} ms  SPI_GETSCREENSAVERRUNNING={1}' -f $elapsed, $stateText
        if ($Mode -eq 'blank') {
            $alive = -not $saverProcess.HasExited
            $line += ('  saver process alive={0}' -f $alive)
            if (-not $alive -and $null -eq $endedMs) { $endedMs = $elapsed }
        } elseif ($state -eq 0 -and $null -ne $firstTrueMs -and $null -eq $endedMs) {
            $endedMs = $elapsed
        }

        Write-Output $line
        Start-Sleep -Milliseconds 250
    }

    # Summary. For own and desktop, the end is the first FALSE after a TRUE. For blank, it is the process exit.
    $firstText = 'never'
    if ($null -ne $firstTrueMs) { $firstText = "$firstTrueMs ms" }

    $endText = 'still running at 10 s'
    if ($null -ne $endedMs) {
        if ($Mode -eq 'blank') {
            $endText = "$endedMs ms (saver process exited)"
        } else {
            $endText = "$endedMs ms (SPI back to false)"
        }
    } elseif ($Mode -ne 'blank' -and $null -eq $firstTrueMs) {
        $endText = 'never started'
    }

    Write-Output ''
    Write-Output ("Summary ({0}): first SPI_GETSCREENSAVERRUNNING true at {1}; saver ended at {2}" -f $Mode, $firstText, $endText)
    Write-Output 'Sampling resolution is 250 ms. If the saver is still on screen, move the mouse or press a key to end it.'
}
finally {
    # Remove the hidden window. The screensaver itself is not stopped here.
    if ($windowHandle.ToInt64() -ne 0) {
        [TelaVivaScreensaverProbe]::DestroyHiddenWindow($windowHandle)
        Write-Output 'Hidden window destroyed.'
    }
}
