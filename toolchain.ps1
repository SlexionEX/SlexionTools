# ---------------------------------------------------------------------------
#  Toolchain discovery for Slexion UUP Builder / SlexionTools.
#
#  Dot-source this file, then call the two resolvers:
#
#      . "$PSScriptRoot\toolchain.ps1"
#      $qt = Resolve-QtKit
#      $tc = Resolve-MsvcToolchain
#
#  Nothing machine specific is hard coded: the Qt kit is taken from
#  QT_ROOT_DIR first, then from a list of conventional install locations
#  (including a recursive search); MSVC and the Windows SDK are found by
#  scanning the Visual Studio installation.
# ---------------------------------------------------------------------------

function Get-SortedByVersion {
    <# Sorts directory names that look like versions, newest first. #>
    param([object[]]$Items)
    $Items |
        Where-Object { $_.Name -match '^\d+(\.\d+)*$' } |
        Sort-Object { [version]$_.Name } -Descending
}

function Resolve-QtKit {
    <#
      Returns the path of a Qt 6 msvc2022_64 kit, or $null when none is found.
      Set QT_ROOT_DIR to point at a specific installation.
    #>
    $candidates = @()

    if ($env:QT_ROOT_DIR) { $candidates += $env:QT_ROOT_DIR }
    $candidates += @(
        "C:\Qt\6.12.0\msvc2022_64",
        "C:\Qt\6.11.1\msvc2022_64",
        "D:\Qt\6.12.0\msvc2022_64",
        "D:\Qt\6.11.1\msvc2022_64",
        "D:\Programs\Qt\6.12.0\msvc2022_64",
        "D:\Programs\Qt\6.11.1\msvc2022_64",
        "Z:\Qt\6.12.0\msvc2022_64",
        "Z:\Qt\6.11.1\msvc2022_64",
        "Z:\Programs\Qt\6.12.0\msvc2022_64",
        "Z:\Programs\Qt\6.11.1\msvc2022_64"
    )

    foreach ($c in $candidates) {
        if (-not $c) { continue }
        # A drive letter may not be mapped in this session (network shares).
        # Join-Path throws on a missing drive, which would abort the whole
        # scan, so probe the drive first and swallow any path error.
        if (-not (Test-Path -LiteralPath $c -ErrorAction SilentlyContinue)) { continue }
        $probe = Join-Path $c "lib\cmake\Qt6\Qt6Config.cmake" -ErrorAction SilentlyContinue
        if (-not $probe) { continue }
        if (Test-Path -LiteralPath $probe -ErrorAction SilentlyContinue) { return $c }
    }

    # Last resort: search the usual roots for Qt6Config.cmake.
    foreach ($root in @("C:\Qt", "D:\Qt", "D:\Programs\Qt", "Z:\Qt", "Z:\Programs\Qt",
                        "C:\Program Files\Qt")) {
        if (-not (Test-Path -LiteralPath $root -ErrorAction SilentlyContinue)) { continue }
        $hit = Get-ChildItem -LiteralPath $root -Filter "Qt6Config.cmake" -File -Recurse -ErrorAction SilentlyContinue |
               Where-Object { $_.FullName -match "msvc2022_64" } | Select-Object -First 1
        if ($hit) {
            # ...\<version>\msvc2022_64\lib\cmake\Qt6\Qt6Config.cmake
            return (Split-Path (Split-Path (Split-Path $hit.FullName -Parent) -Parent) -Parent)
        }
    }
    return $null
}

function Resolve-MsvcToolchain {
    <#
      Returns a hashtable with the MSVC toolset root and the Windows SDK
      version, e.g. @{ Msvc = "C:\...\MSVC\14.52.37025"; Sdk = "10.0.28000.0" }.
      Returns $null when MSVC cannot be located.
    #>
    $roots = @(
        "C:\Program Files\Microsoft Visual Studio",
        "C:\Program Files (x86)\Microsoft Visual Studio"
    )

    $msvc = $null
    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root -ErrorAction SilentlyContinue)) { continue }
        # Layout: <root>\<year>\<edition>\VC\Tools\MSVC\<toolset>
        $sets = Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue |
                ForEach-Object {
                    Get-ChildItem -LiteralPath $_.FullName -Directory -ErrorAction SilentlyContinue
                } |
                ForEach-Object {
                    $p = Join-Path $_.FullName "VC\Tools\MSVC"
                    if (Test-Path $p) { Get-ChildItem -LiteralPath $p -Directory -ErrorAction SilentlyContinue }
                }
        $hit = Get-SortedByVersion -Items @($sets) | Select-Object -First 1
        if ($hit) { $msvc = $hit.FullName; break }
    }
    if (-not $msvc) { return $null }

    $sdk = $null
    $sdkIncludeRoot = "C:\Program Files (x86)\Windows Kits\10\Include"
    if (Test-Path -LiteralPath $sdkIncludeRoot -ErrorAction SilentlyContinue) {
        $sdk = (Get-SortedByVersion -Items @(Get-ChildItem -LiteralPath $sdkIncludeRoot -Directory -ErrorAction SilentlyContinue) |
                Select-Object -First 1).Name
    }

    # The kit root (bin / Include / Lib live under it)
    $sdkRoot = "C:\Program Files (x86)\Windows Kits\10"

    return @{ Msvc = $msvc; Sdk = $sdk; SdkRoot = $sdkRoot }
}

function Resolve-CmakeExe {
    <#
      Returns the path of cmake.exe, or $null when it is only available via PATH.
      Override with the CMAKE_EXE environment variable.
    #>
    if ($env:CMAKE_EXE -and (Test-Path -LiteralPath $env:CMAKE_EXE -ErrorAction SilentlyContinue)) {
        return $env:CMAKE_EXE
    }

    $candidates = @(
        "C:\Program Files\CMake\bin\cmake.exe",
        "C:\Program Files (x86)\CMake\bin\cmake.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c -ErrorAction SilentlyContinue) { return $c }
    }

    # Qt ships a CMake build too
    $qt = Resolve-QtKit
    if ($qt) {
        $qtBin = Join-Path (Split-Path (Split-Path $qt -Parent) -Parent) "Tools\CMake_64\bin\cmake.exe" -ErrorAction SilentlyContinue
        if ($qtBin -and (Test-Path -LiteralPath $qtBin -ErrorAction SilentlyContinue)) { return $qtBin }
    }

    return "cmake"   # rely on PATH
}

function Resolve-NinjaExe {
    <#
      Returns the path of ninja.exe, or $null when it cannot be found.
      Override with the NINJA_EXE environment variable.
    #>
    if ($env:NINJA_EXE -and (Test-Path -LiteralPath $env:NINJA_EXE -ErrorAction SilentlyContinue)) {
        return $env:NINJA_EXE
    }

    $candidates = @(
        "C:\Program Files\CMake\bin\ninja.exe",
        "C:\Program Files (x86)\CMake\bin\ninja.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c -ErrorAction SilentlyContinue) { return $c }
    }

    # Qt ships Ninja under <qt-root>\Tools\Ninja
    $qt = Resolve-QtKit
    if ($qt) {
        $toolsRoot = Split-Path (Split-Path $qt -Parent) -Parent
        $ninja = Join-Path $toolsRoot "Tools\Ninja\ninja.exe" -ErrorAction SilentlyContinue
        if ($ninja -and (Test-Path -LiteralPath $ninja -ErrorAction SilentlyContinue)) { return $ninja }
    }

    return $null
}
