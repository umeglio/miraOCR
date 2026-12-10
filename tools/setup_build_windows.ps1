<#
.SYNOPSIS
  Prepara la toolchain C++17 di miraOCR su Windows.
.DESCRIPTION
  Con -Install usa WinGet per MSYS2 e pacman per GCC UCRT64, CMake e Ninja.
  Python è facoltativo e serve soltanto per gli script di verifica.
  Non installa librerie usate a runtime da miraOCR.
.EXAMPLE
  .\tools\setup_build_windows.ps1 -Check
  .\tools\setup_build_windows.ps1 -DryRun
  .\tools\setup_build_windows.ps1 -Install -WithPython
  .\tools\setup_build_windows.ps1 -DryRun -MsysRoot 'D:\dev\msys64'
  .\tools\setup_build_windows.ps1 -Install -MsysRoot 'D:\dev\msys64'
# Fonti ufficiali:
# https://learn.microsoft.com/windows/package-manager/winget/install
# https://www.msys2.org/docs/ci/
# https://www.msys2.org/docs/cmake/
#>
[CmdletBinding()]
param(
    [switch]$Install,
    [switch]$Check,
    [switch]$DryRun,
    [switch]$WithPython,
    [string]$MsysRoot
)

$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw 'Questo script è per Windows. Su Linux/macOS usare setup_build_unix.sh.'
}
$modeCount = [int][bool]$Install + [int][bool]$Check + [int][bool]$DryRun
if ($modeCount -gt 1) { throw 'Usare una sola modalità: -Install, -Check o -DryRun.' }
if ($modeCount -eq 0) { $Check = $true }
$explicitRoot = -not [string]::IsNullOrWhiteSpace($MsysRoot)
if ($explicitRoot) { $MsysRoot = [IO.Path]::GetFullPath($MsysRoot) }

function Find-MsysRoot {
    param([string]$Preferred, [bool]$OnlyPreferred)
    $candidates = [System.Collections.Generic.List[string]]::new()
    foreach ($candidate in @($Preferred)) {
        if (-not [string]::IsNullOrWhiteSpace($candidate)) { $candidates.Add($candidate) }
    }
    if (-not $OnlyPreferred) {
        foreach ($candidate in @($env:MSYS2_ROOT, $env:MSYS2_DIR)) {
            if (-not [string]::IsNullOrWhiteSpace($candidate)) { $candidates.Add($candidate) }
        }
        if ($env:SystemDrive) { $candidates.Add((Join-Path $env:SystemDrive 'msys64')) }
        if ($env:LOCALAPPDATA) {
            $candidates.Add((Join-Path $env:LOCALAPPDATA 'Programs\MSYS2'))
            $candidates.Add((Join-Path $env:LOCALAPPDATA 'msys64'))
        }
        if ($env:ProgramFiles) { $candidates.Add((Join-Path $env:ProgramFiles 'MSYS2')) }
    }
    foreach ($candidate in $candidates) {
        $bash = Join-Path $candidate 'usr\bin\bash.exe'
        if (Test-Path -LiteralPath $bash -PathType Leaf) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    return $null
}

function Add-UcrtPath {
    param([string]$Root)
    if (-not $Root) { return }
    $ucrtBin = Join-Path $Root 'ucrt64\bin'
    if (-not (Test-Path -LiteralPath $ucrtBin -PathType Container)) { return }
    $existing = @($env:PATH -split ';' | Where-Object { $_ -ieq $ucrtBin })
    if ($existing.Count -eq 0) { $env:PATH = "$ucrtBin;$env:PATH" }
}

function Get-ToolPath {
    param([string]$Name, [string]$Root, [bool]$StrictRoot)
    if ($Root) {
        $candidate = Join-Path $Root "ucrt64\bin\$Name.exe"
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    }
    if ($StrictRoot) { return $null }
    $command = Get-Command -Name $Name -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($command) { return $command.Source }
    return $null
}

function Test-Executable {
    param([string]$Name, [string]$Root, [bool]$StrictRoot)
    $path = Get-ToolPath -Name $Name -Root $Root -StrictRoot $StrictRoot
    if (-not $path) { return $false }
    try {
        $null = & $path --version 2>$null
        return ($LASTEXITCODE -eq 0)
    } catch { return $false }
}

function Test-Cxx17 {
    param([string]$Root, [bool]$StrictRoot)
    $path = Get-ToolPath -Name 'g++' -Root $Root -StrictRoot $StrictRoot
    if (-not $path) { return $false }
    $source = '#include <thread>' + [Environment]::NewLine +
        'int main() { std::thread worker([]{}); worker.join(); return 0; }'
    try {
        $null = $source | & $path -std=c++17 -pthread -x c++ -fsyntax-only - 2>$null
        return ($LASTEXITCODE -eq 0)
    } catch { return $false }
}

function Test-CMake {
    param([string]$Root, [bool]$StrictRoot)
    $path = Get-ToolPath -Name 'cmake' -Root $Root -StrictRoot $StrictRoot
    if (-not $path) { return $false }
    try {
        $lines = @(& $path --version 2>$null)
        if ($LASTEXITCODE -ne 0 -or $lines.Count -eq 0) { return $false }
        $match = [regex]::Match($lines[0], '(\d+)\.(\d+)(?:\.(\d+))?')
        if (-not $match.Success) { return $false }
        $patch = if ($match.Groups[3].Success) { $match.Groups[3].Value } else { '0' }
        $version = [Version]::Parse(
            "$($match.Groups[1].Value).$($match.Groups[2].Value).$patch")
        return ($version -ge [Version]'3.21.0')
    } catch { return $false }
}

function Get-Status {
    param([string]$Root, [bool]$NeedPython, [bool]$StrictRoot)
    $compiler = Test-Cxx17 -Root $Root -StrictRoot $StrictRoot
    $cmake = Test-CMake -Root $Root -StrictRoot $StrictRoot
    $ninja = Test-Executable -Name 'ninja' -Root $Root -StrictRoot $StrictRoot
    $python = if ($NeedPython) {
        Test-Executable -Name 'python' -Root $Root -StrictRoot $StrictRoot
    } else { $true }
    $pythonText = if ($NeedPython) { "$python" } else { 'facoltativo' }
    Write-Host ("g++ C++17/std::thread: {0}; CMake >= 3.21: {1}; Ninja: {2}; Python: {3}" -f
        $compiler, $cmake, $ninja, $pythonText)
    return ($compiler -and $cmake -and $ninja -and $python)
}

$foundRoot = Find-MsysRoot -Preferred $MsysRoot -OnlyPreferred $explicitRoot
$ready = Get-Status -Root $foundRoot -NeedPython ([bool]$WithPython) -StrictRoot $explicitRoot

if ($Check) {
    if (-not $ready) {
        throw 'Toolchain incompleta. Eseguire -Install per scaricarla.'
    }
    Write-Host 'Toolchain pronta.'
    return
}

if ($ready) {
    if ($Install) { Add-UcrtPath -Root $foundRoot }
    Write-Host 'Toolchain già pronta; nessun download necessario.'
    return
}

$packages = @(
    'mingw-w64-ucrt-x86_64-gcc',
    'mingw-w64-ucrt-x86_64-cmake',
    'mingw-w64-ucrt-x86_64-ninja'
)
if ($WithPython) { $packages += 'mingw-w64-ucrt-x86_64-python' }

if ($DryRun) {
    if (-not $foundRoot) {
        if ($explicitRoot) {
            Write-Host ('Previsto: winget install --id MSYS2.MSYS2 --exact --source winget --location "{0}"' -f $MsysRoot)
        } else {
            Write-Host 'Previsto: winget install --id MSYS2.MSYS2 --exact --source winget'
        }
    }
    Write-Host 'Previsto: due aggiornamenti MSYS2 con pacman --noconfirm -Syuu'
    Write-Host "Previsto: pacman --noconfirm --needed -S $($packages -join ' ')"
    Write-Host 'Nessun download o installazione eseguiti.'
    return
}

if (-not $foundRoot) {
    if (-not (Get-Command -Name 'winget' -CommandType Application -ErrorAction SilentlyContinue)) {
        throw 'WinGet non disponibile. Installare MSYS2 da https://www.msys2.org/ e rilanciare con -MsysRoot <cartella>.'
    }
    $wingetArgs = @('install', '--id', 'MSYS2.MSYS2', '--exact', '--source', 'winget',
                    '--accept-package-agreements', '--accept-source-agreements')
    if ($explicitRoot) { $wingetArgs += @('--location', $MsysRoot) }
    & winget @wingetArgs
    if ($LASTEXITCODE -ne 0) {
        throw "Installazione MSYS2 tramite WinGet fallita (codice $LASTEXITCODE)."
    }
    $foundRoot = Find-MsysRoot -Preferred $MsysRoot -OnlyPreferred $explicitRoot
    if (-not $foundRoot) {
        if ($explicitRoot) {
            throw "MSYS2 non trovato nella directory richiesta: $MsysRoot. Verificare l'esito di WinGet."
        }
        throw 'MSYS2 installato ma non individuato. Rilanciare con -MsysRoot <cartella MSYS2>.'
    }
}

$bash = Join-Path $foundRoot 'usr\bin\bash.exe'
$oldMsSystem = $env:MSYSTEM
$oldChereInvoking = $env:CHERE_INVOKING
try {
    $env:MSYSTEM = 'UCRT64'
    $env:CHERE_INVOKING = 'yes'
    # Un aggiornamento del core MSYS2 può richiedere un secondo processo.
    & $bash -lc 'pacman --noconfirm -Syuu'
    if ($LASTEXITCODE -ne 0) {
        throw "Primo aggiornamento MSYS2 fallito (codice $LASTEXITCODE). Rilanciare lo script."
    }
    & $bash -lc 'pacman --noconfirm -Syuu'
    if ($LASTEXITCODE -ne 0) {
        throw "Secondo aggiornamento MSYS2 fallito (codice $LASTEXITCODE). Rilanciare lo script."
    }
    $packageCommand = 'pacman --noconfirm --needed -S ' + ($packages -join ' ')
    & $bash -lc $packageCommand
    if ($LASTEXITCODE -ne 0) {
        throw "Installazione pacchetti UCRT64 fallita (codice $LASTEXITCODE)."
    }
} finally {
    if ($null -eq $oldMsSystem) { Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue }
    else { $env:MSYSTEM = $oldMsSystem }
    if ($null -eq $oldChereInvoking) { Remove-Item Env:CHERE_INVOKING -ErrorAction SilentlyContinue }
    else { $env:CHERE_INVOKING = $oldChereInvoking }
}

Add-UcrtPath -Root $foundRoot
if (-not (Get-Status -Root $foundRoot -NeedPython ([bool]$WithPython) -StrictRoot $explicitRoot)) {
    throw 'Installazione completata, ma i comandi non sono disponibili. Aprire un nuovo terminale UCRT64 o verificare -MsysRoot.'
}
Write-Host 'Toolchain miraOCR pronta nella sessione PowerShell corrente.'
Write-Host 'Nella root del progetto: cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release'
Write-Host 'Poi: cmake --build build --parallel'
