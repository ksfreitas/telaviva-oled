<#
.SYNOPSIS
Removes TelaViva OLED for the current user.

.DESCRIPTION
Stops TelaViva.exe only when it runs from the install folder. Then it removes the HKCU Run
value that launch at login writes, the Start menu shortcut, the Settings > Apps entry and the
install folder. The settings, calibration and logs folder (%LOCALAPPDATA%\TelaVivaOLED), the
HKCU\Software\TelaVivaOLED registry key and the saved sensor credentials (generic Credential Manager
entries named TelaVivaOLED/homeassistant/... and the older TelaVivaOLED/mqtt/...) are kept unless
-RemoveUserData is given. Nothing else is changed.

When this script runs from inside the install folder, it copies itself to %TEMP%, runs that
copy, waits for it and returns its exit code. The install folder can then be deleted.

Exit codes: 0 when every step succeeded (or the WhatIf preview finished), 1 when a step failed.
Each failed step is named on stderr.

.PARAMETER InstallDir
Install folder. Default: the folder this script is in, when it contains TelaViva.exe,
otherwise %LOCALAPPDATA%\Programs\TelaVivaOLED.

.PARAMETER RemoveUserData
Also delete %LOCALAPPDATA%\TelaVivaOLED, the HKCU\Software\TelaVivaOLED registry key and the saved
sensor credentials (Credential Manager entries whose name starts with TelaVivaOLED/homeassistant/, and
the older TelaVivaOLED/mqtt/ entries).
Interactive runs ask for a typed DELETE first.
With -Quiet the switch pair is the consent, and nothing is asked.

.PARAMETER Quiet
No prompts and no pause at the end. The relaunched copy runs in a hidden window.

.PARAMETER Relaunched
Internal. Set when the temporary copy runs the uninstall.
#>
[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$InstallDir = '',

    [switch]$RemoveUserData,

    [switch]$Quiet,

    [switch]$Relaunched
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# These names must match the app and the installer. The Run value name is kValueName in
# native/windows/Platform/LaunchAtLogin.cpp. The data folder is the one AppPaths.cpp uses.
$appName = 'TelaViva OLED'
$exeName = 'TelaViva.exe'
$runKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runValueName = 'TelaVivaOLED'
$uninstallKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\TelaVivaOLED'
$shortcutName = 'TelaViva OLED.lnk'
# The app's per-user settings key (AppController writes it under HKCU\Software\TelaVivaOLED). Only -RemoveUserData deletes it.
$userKeyPath = 'HKCU:\Software\TelaVivaOLED'
# The saved sensor credentials: one generic Credential Manager entry per Home Assistant address, named
# <prefix><normalized address> (native/windows/Platform/SensorTokenStore.h). The credentials saved by an earlier
# version's sensor support, named TelaVivaOLED/mqtt/<host>:<port>, are removed too. They are listed with CredEnumerateW, not
# cmdkey, so the match does not depend on the language of cmdkey's output.
$credentialPrefixes = @('TelaVivaOLED/homeassistant/', 'TelaVivaOLED/mqtt/')
$credentialNativeSource = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;

namespace TelaVivaOLED
{
    // Generic Credential Manager entries of the current user (CRED_TYPE_GENERIC is 1).
    public static class CredentialNative
    {
        private const uint CredTypeGeneric = 1;
        private const int ErrorNotFound = 1168;

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        public struct NativeCredential
        {
            public uint Flags;
            public uint Type;
            public IntPtr TargetName;
            public IntPtr Comment;
            public long LastWritten;
            public uint CredentialBlobSize;
            public IntPtr CredentialBlob;
            public uint Persist;
            public uint AttributeCount;
            public IntPtr Attributes;
            public IntPtr TargetAlias;
            public IntPtr UserName;
        }

        [DllImport("advapi32.dll", EntryPoint = "CredEnumerateW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool CredEnumerate(string filter, uint flags, out uint count, out IntPtr credentials);

        [DllImport("advapi32.dll", SetLastError = true)]
        private static extern void CredFree(IntPtr buffer);

        [DllImport("advapi32.dll", EntryPoint = "CredDeleteW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool CredDelete(string target, uint type, uint flags);

        // The target names of the generic credentials whose name starts with the prefix.
        public static List<string> ListGenericTargets(string prefix)
        {
            var names = new List<string>();
            uint count;
            IntPtr list;
            if (!CredEnumerate(prefix + "*", 0, out count, out list))
            {
                int error = Marshal.GetLastWin32Error();
                if (error == ErrorNotFound)
                {
                    return names;
                }
                throw new Win32Exception(error);
            }
            try
            {
                int total = (int)count;
                for (int i = 0; i < total; i++)
                {
                    IntPtr entry = Marshal.ReadIntPtr(list, i * IntPtr.Size);
                    NativeCredential credential = (NativeCredential)Marshal.PtrToStructure(entry, typeof(NativeCredential));
                    if (credential.Type != CredTypeGeneric)
                    {
                        continue;
                    }
                    string name = Marshal.PtrToStringUni(credential.TargetName);
                    if (name != null && name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                    {
                        names.Add(name);
                    }
                }
            }
            finally
            {
                CredFree(list);
            }
            return names;
        }

        public static void DeleteGeneric(string target)
        {
            if (!CredDelete(target, CredTypeGeneric, 0))
            {
                throw new Win32Exception(Marshal.GetLastWin32Error());
            }
        }
    }
}
'@

# Removal steps keep going after a failure, so one run reports every step that failed.
$failures = New-Object System.Collections.Generic.List[string]

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("ERROR: $Message")
    exit 1
}

function Add-Failure {
    param([string]$Step, [string]$Message)
    $script:failures.Add("$Step ($Message)")
    [Console]::Error.WriteLine("ERROR: $Step failed: $Message")
}

# Target names of the saved sensor credentials. Throws when the Credential Manager cannot be listed.
function Get-SavedSensorTargets {
    if (-not ('TelaVivaOLED.CredentialNative' -as [type])) {
        Add-Type -TypeDefinition $credentialNativeSource -Language CSharp
    }
    $targets = @()
    foreach ($prefix in $credentialPrefixes) {
        $targets += @([TelaVivaOLED.CredentialNative]::ListGenericTargets($prefix))
    }
    return $targets
}

# Deletes one saved sensor credential by its target name. Throws when the entry cannot be deleted.
function Remove-SavedSensorCredential {
    param([string]$Target)
    [TelaVivaOLED.CredentialNative]::DeleteGeneric($Target)
}

function Test-IsUnder {
    param([string]$Path, [string]$Dir)
    $child = [System.IO.Path]::GetFullPath($Path).TrimEnd('\') + '\'
    $parent = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\') + '\'
    return $child.StartsWith($parent, [StringComparison]::OrdinalIgnoreCase)
}

function Get-AppProcessesFromDir {
    param([string]$Dir)
    $found = @()
    foreach ($proc in @(Get-Process -Name 'TelaViva' -ErrorAction SilentlyContinue)) {
        $procPath = $null
        try { $procPath = $proc.Path } catch { $procPath = $null }
        if ($procPath -and (Test-IsUnder -Path $procPath -Dir $Dir)) { $found += $proc }
    }
    return $found
}

try {
    # Leave the install folder first: a process whose current directory is inside it blocks its deletion.
    # Set-Location moves only the PowerShell location; SetCurrentDirectory also releases the process cwd.
    if ($Relaunched) {
        Set-Location -LiteralPath $env:TEMP
        [System.IO.Directory]::SetCurrentDirectory($env:TEMP)
    }
    $scriptPath = [System.IO.Path]::GetFullPath($PSCommandPath)
    $scriptDir = [System.IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\')

    if ([string]::IsNullOrEmpty($InstallDir)) {
        if (Test-Path -LiteralPath (Join-Path $scriptDir $exeName) -PathType Leaf) {
            $InstallDir = $scriptDir
        }
        else {
            $InstallDir = Join-Path $env:LOCALAPPDATA 'Programs\TelaVivaOLED'
        }
    }
    $installFull = [System.IO.Path]::GetFullPath($InstallDir).TrimEnd('\')
    if ([string]::IsNullOrEmpty($installFull) -or $installFull -match '^[A-Za-z]:$') {
        Fail "Refusing to remove a drive root: $InstallDir"
    }

    # Only remove a folder that is clearly a TelaViva OLED install.
    if (Test-Path -LiteralPath $installFull) {
        if (-not (Test-Path -LiteralPath $installFull -PathType Container)) {
            Fail "The install path is a file, nothing was removed: $installFull"
        }
        if (-not (Test-Path -LiteralPath (Join-Path $installFull $exeName) -PathType Leaf)) {
            Fail "The folder does not contain $exeName, so it is not removed: $installFull"
        }
    }

    # Running from inside the install folder would block its deletion, so run a temporary copy and
    # wait for it. The copy gets the same parameters, so WhatIf, Quiet and RemoveUserData still apply.
    if (-not $Relaunched -and (Test-IsUnder -Path $scriptPath -Dir $installFull)) {
        $tempCopy = Join-Path ([System.IO.Path]::GetTempPath()) ('TelaVivaOLED-Uninstall-' + [guid]::NewGuid().ToString('N') + '.ps1')
        Set-Location -LiteralPath $env:TEMP
        # Same reason as above: the parent must not pin the install folder while it waits.
        [System.IO.Directory]::SetCurrentDirectory($env:TEMP)
        try {
            Copy-Item -LiteralPath $scriptPath -Destination $tempCopy
        }
        catch {
            Fail "Could not copy the uninstaller to the temp folder: $($_.Exception.Message)"
        }
        $childArgs = '-NoProfile -ExecutionPolicy Bypass -File "{0}" -InstallDir "{1}" -Relaunched' -f $tempCopy, $installFull
        if ($RemoveUserData) { $childArgs += ' -RemoveUserData' }
        if ($Quiet) { $childArgs += ' -Quiet' }
        if ($WhatIfPreference) { $childArgs += ' -WhatIf' }
        $startParams = @{ FilePath = 'powershell.exe'; ArgumentList = $childArgs; WorkingDirectory = $env:TEMP; Wait = $true; PassThru = $true }
        if ($Quiet) {
            $startParams['WindowStyle'] = 'Hidden'
        }
        else {
            Write-Host 'Running the uninstall from a temporary copy.'
        }
        $child = Start-Process @startParams
        # The copy has exited by now, so it can be removed. Best effort only.
        try { Remove-Item -LiteralPath $tempCopy -Force -ErrorAction Stop } catch { }
        exit $child.ExitCode
    }

    # Stop the app only when it runs from this install folder.
    try {
        foreach ($proc in @(Get-AppProcessesFromDir -Dir $installFull)) {
            if ($PSCmdlet.ShouldProcess("$exeName (PID $($proc.Id))", 'Stop running app')) {
                Stop-Process -Id $proc.Id -Force
                Wait-Process -Id $proc.Id -Timeout 10 -ErrorAction SilentlyContinue
            }
        }
    }
    catch {
        Add-Failure 'Stop TelaViva.exe' $_.Exception.Message
    }

    # Remove only the value the app writes. Its name is exact, so an unrelated Run entry is never touched.
    try {
        $runItem = Get-ItemProperty -Path $runKeyPath -Name $runValueName -ErrorAction SilentlyContinue
        if ($runItem -and ($runItem.PSObject.Properties.Name -contains $runValueName)) {
            if ($PSCmdlet.ShouldProcess("$runKeyPath\$runValueName", 'Remove launch at login value')) {
                Remove-ItemProperty -Path $runKeyPath -Name $runValueName -ErrorAction Stop
            }
        }
    }
    catch {
        Add-Failure 'Remove the launch-at-login value' $_.Exception.Message
    }

    try {
        $programsDir = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
        $shortcutPath = Join-Path $programsDir $shortcutName
        if (Test-Path -LiteralPath $shortcutPath -PathType Leaf) {
            if ($PSCmdlet.ShouldProcess($shortcutPath, 'Remove Start menu shortcut')) {
                Remove-Item -LiteralPath $shortcutPath -Force
            }
        }
    }
    catch {
        Add-Failure 'Remove the Start menu shortcut' $_.Exception.Message
    }

    try {
        if (Test-Path -LiteralPath $uninstallKeyPath) {
            if ($PSCmdlet.ShouldProcess($uninstallKeyPath, 'Remove uninstall entry')) {
                Remove-Item -LiteralPath $uninstallKeyPath -Recurse -Force
            }
        }
    }
    catch {
        Add-Failure 'Remove the Settings > Apps entry' $_.Exception.Message
    }

    # Retry briefly: antivirus scans and handle releases can hold files for a moment after the app stops.
    if (Test-Path -LiteralPath $installFull -PathType Container) {
        if ($PSCmdlet.ShouldProcess($installFull, 'Remove install folder')) {
            $removed = $false
            $lastError = ''
            for ($attempt = 1; $attempt -le 5 -and -not $removed; $attempt++) {
                try {
                    Remove-Item -LiteralPath $installFull -Recurse -Force -ErrorAction Stop
                    $removed = $true
                }
                catch {
                    $lastError = $_.Exception.Message
                    if ($attempt -lt 5) { Start-Sleep -Milliseconds 500 }
                }
            }
            if (-not $removed) {
                Add-Failure 'Remove the install folder' "$installFull could not be removed after 5 attempts: $lastError Quit $appName and run the uninstaller again."
            }
        }
    }

    # The per-user data is the settings, calibration and logs folder, the registry key and the saved sensor credentials.
    # -RemoveUserData deletes all of them after one consent (a typed DELETE, or the Quiet pair). Each deletion is its
    # own step, so a failure in one does not skip the others. An item that is absent is skipped without a message.
    $dataDir = Join-Path $env:LOCALAPPDATA 'TelaVivaOLED'
    $sensorTargets = @()
    $sensorListFailed = $false
    try {
        $sensorTargets = @(Get-SavedSensorTargets)
    }
    catch {
        # A listing failure fails the run only when the credentials are to be removed. Otherwise they are kept, and
        # the kept message below says that they could not be listed.
        $sensorListFailed = $true
        if ($RemoveUserData) {
            Add-Failure 'List the saved sensor credentials' $_.Exception.Message
        }
    }
    try {
        $userDataItems = @()
        if (Test-Path -LiteralPath $dataDir -PathType Container) { $userDataItems += $dataDir }
        if (Test-Path -LiteralPath $userKeyPath) { $userDataItems += $userKeyPath }
        $userDataParts = @($userDataItems)
        if ($sensorTargets.Count -gt 0) { $userDataParts += "$($sensorTargets.Count) saved sensor credential(s) in Credential Manager" }
        $userDataList = $userDataParts -join ' and '
        if ($RemoveUserData -and $userDataParts.Count -gt 0) {
            if ($WhatIfPreference) {
                Write-Host "What if: would delete $userDataList"
            }
            else {
                $confirmed = $Quiet
                if (-not $Quiet) {
                    $answer = Read-Host "Delete $userDataList? Type DELETE to confirm"
                    $confirmed = ($answer -ceq 'DELETE')
                }
                if ($confirmed) {
                    foreach ($item in $userDataItems) {
                        try {
                            Remove-Item -LiteralPath $item -Recurse -Force -ErrorAction Stop
                            Write-Host "Deleted: $item"
                        }
                        catch {
                            Add-Failure "Remove $item" $_.Exception.Message
                        }
                    }
                    foreach ($target in $sensorTargets) {
                        try {
                            Remove-SavedSensorCredential -Target $target
                            Write-Host 'Deleted: a saved sensor credential'
                        }
                        catch {
                            Add-Failure 'Remove a saved sensor credential' $_.Exception.Message
                        }
                    }
                }
                else {
                    Write-Host "Kept: $userDataList"
                }
            }
        }
        elseif ($userDataParts.Count -gt 0) {
            Write-Host "Kept: $userDataList (pass -RemoveUserData to delete them)"
        }
        if ($sensorListFailed -and -not $RemoveUserData) {
            Write-Host 'Kept: the saved sensor credentials in Credential Manager, which could not be listed (pass -RemoveUserData to delete them)'
        }
    }
    catch {
        Add-Failure 'Remove the user data' $_.Exception.Message
    }

    Write-Host ''
    if ($failures.Count -gt 0) {
        [Console]::Error.WriteLine('ERROR: The uninstall did not finish. Failed steps: ' + ($failures -join '; '))
        $exitCode = 1
    }
    elseif ($WhatIfPreference) {
        Write-Host 'Preview finished. Nothing was changed.'
        $exitCode = 0
    }
    else {
        Write-Host "$appName was removed."
        $exitCode = 0
    }

    if ($Relaunched -and -not $Quiet) {
        Read-Host 'Press Enter to close this window' | Out-Null
    }
    exit $exitCode
}
catch {
    Fail $_.Exception.Message
}
