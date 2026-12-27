# Builds the SyncPlay Windows installer.
#
#   1. (optionally) builds the Release binary
#   2. stages the exe, only the Qt parts it uses, the other DLLs, yt-dlp and the licences
#   3. starts the staged copy once, hidden and with nothing else on PATH, to prove it is complete
#   4. compiles packaging\SyncPlay.iss with Inno Setup (ISCC)
#
# Usage:
#   packaging\build_installer.ps1 [-BuildDir <cmake build>] [-OutDir <folder>] [-Version 2.0.0] [-SkipBuild]
#
# Where Qt, libmpv and the vcpkg libraries are is read from the build's CMakeCache.txt.

param(
    [string]$BuildDir = "",
    [string]$OutDir = $PSScriptRoot,
    [string]$Version = "",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $repo "build\release" } # as in CMakePresets.json

# The version is declared once, in CMakeLists.txt.
if (-not $Version) {
    $line = Select-String -Path (Join-Path $repo "CMakeLists.txt") -Pattern 'project\(SyncPlay VERSION ([0-9.]+)'
    if (-not $line) { throw "Could not read the version from CMakeLists.txt; pass -Version." }
    $Version = $line.Matches[0].Groups[1].Value
}
$stage = Join-Path $OutDir "stage"
$dist = Join-Path $OutDir "dist"

# --- 1. build ---
if (-not $SkipBuild) {
    Write-Host "==> Building Release" -ForegroundColor Cyan
    cmake --build $BuildDir --target SyncPlay
    if ($LASTEXITCODE -ne 0) { throw "Build failed (exit $LASTEXITCODE)" }
}
$exe = Join-Path $BuildDir "SyncPlay.exe"
if (-not (Test-Path $exe)) { throw "SyncPlay.exe not found at $exe - build first." }
$built = (Get-Item $exe).VersionInfo.ProductVersion
if ($built -ne $Version) { throw "SyncPlay.exe is version '$built', the installer would say '$Version'. Build again." }

$cache = Get-Content (Join-Path $BuildDir "CMakeCache.txt")
function Get-CacheValue([string]$name) {
    $hit = $cache | Select-String "^$([regex]::Escape($name)):[A-Z]+=(.+)$" | Select-Object -First 1
    if (-not $hit) { throw "$name is not in CMakeCache.txt" }
    return $hit.Matches[0].Groups[1].Value
}
if ((Get-CacheValue "SYNCPLAY_UI_DEMO") -eq "ON") { throw "This is a demo build of the interface, not the app." }
$qt = (Resolve-Path (Join-Path (Get-CacheValue "Qt6_DIR") "..\..\..")).Path
$mpv = Get-CacheValue "MPV_ROOT"
$vcpkg = (Resolve-Path (Join-Path (Get-CacheValue "LibDataChannel_DIR") "..\..")).Path

# --- 2. stage ---
Write-Host "==> Staging into $stage" -ForegroundColor Cyan
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null
Copy-Item $exe $stage
Copy-Item (Join-Path $mpv "bin\libmpv-2.dll") $stage
Copy-Item (Join-Path $BuildDir "vulkan-1.dll") $stage # our own, see src\platform\vulkan

# Qt. windeployqt finds what the exe and the QML import; the rest of this block takes away what
# it adds "just in case". Direct3D 11 is the only renderer and Basic the only control style.
$deploy = & (Join-Path $qt "bin\windeployqt.exe") --release --no-translations --no-system-d3d-compiler `
    --no-system-dxc-compiler --no-opengl-sw --no-compiler-runtime --no-ffmpeg `
    --skip-plugin-types "generic,qmltooling,sqldrivers,tls,qmllint,platforminputcontexts,virtualkeyboard,position" `
    --qmldir (Join-Path $repo "qml") --plugindir (Join-Path $stage "plugins") (Join-Path $stage "SyncPlay.exe")
if ($LASTEXITCODE -ne 0) { $deploy | Select-Object -Last 15; throw "windeployqt failed (exit $LASTEXITCODE)" }

foreach ($style in "Fusion", "Imagine", "Material", "Universal", "Windows", "FluentWinUI3") {
    Remove-Item (Join-Path $stage "qml\QtQuick\Controls\$style"), (Join-Path $stage "Qt6QuickControls2$style*.dll") `
        -Recurse -Force -ErrorAction SilentlyContinue
}
foreach ($module in "qml\QtQuick\NativeStyle", "qml\QtTest", "qml\QtQuick\Dialogs", "qml\QtQuick\VectorImage", "qml\Qt",
                    "qml\QtQuick\LocalStorage", "qml\QtQuick\Particles", "qml\QtQuick\Shapes\DesignHelpers",
                    "qml\QtQuick\tooling", "qml\QtQml\XmlListModel") {
    Remove-Item (Join-Path $stage $module) -Recurse -Force -ErrorAction SilentlyContinue
}
# Formats that films, chat and the interface use: png is built in.
$formats = Join-Path $stage "plugins\imageformats"
Get-ChildItem $formats -Filter *.dll | Where-Object { $_.BaseName -notin "qjpeg", "qgif", "qwebp", "qsvg", "qico" } | Remove-Item
# Only for editors and debuggers.
Get-ChildItem $stage -Recurse -Include *.qmltypes, *.pdb, *.debug, *.lib | Remove-Item -Force
Get-ChildItem $stage -Recurse -Directory -Filter designer | Remove-Item -Recurse -Force
Set-Content (Join-Path $stage "qt.conf") "[Paths]`r`nPrefix = .`r`nPlugins = plugins`r`nQmlImports = qml" -Encoding ascii

# The other libraries: follow the imports of what is staged, so nothing is missed and nothing is extra.
if (-not (Get-Command dumpbin -ErrorAction SilentlyContinue)) { throw "Run this in an MSVC environment (vcvars64)." }
$todo = [System.Collections.Queue]@((Get-ChildItem $stage -Recurse -Include *.exe, *.dll).FullName)
$seen = @{}
$needed = @{}
while ($todo.Count) {
    $file = $todo.Dequeue()
    if ($seen[$file]) { continue }
    $seen[$file] = $true
    $imports = dumpbin /nologo /dependents $file | Where-Object { $_ -match '^\s{4}(\S+\.dll)\s*$' } | ForEach-Object { $_.Trim() }
    foreach ($dll in $imports) {
        $needed[$dll.ToLower()] = $true
        $target = Join-Path $stage $dll
        if (Test-Path $target) { continue }
        foreach ($from in (Join-Path $vcpkg "bin"), (Join-Path $qt "bin")) {
            $source = Join-Path $from $dll
            if (Test-Path $source) { Copy-Item $source $stage; $todo.Enqueue($target); break }
        }
    }
}
# Qt libraries that belonged only to what was taken away.
do {
    $needed = @{}
    Get-ChildItem $stage -Recurse -Include *.exe, *.dll | ForEach-Object {
        dumpbin /nologo /dependents $_.FullName | Where-Object { $_ -match '^\s{4}(\S+\.dll)\s*$' } |
            ForEach-Object { $needed[$_.Trim().ToLower()] = $true }
    }
    $unused = Get-ChildItem $stage -Filter "Qt6*.dll" | Where-Object { -not $needed[$_.Name.ToLower()] }
    $unused | ForEach-Object { Write-Host "    not needed: $($_.Name)" -ForegroundColor DarkGray; Remove-Item $_.FullName }
} while ($unused)

# VC++ runtime: not on every clean PC, so it lies beside the exe.
if (-not $env:VCToolsRedistDir) { throw "VCToolsRedistDir is not set. Run this in an MSVC environment (vcvars64)." }
$crt = Get-ChildItem (Join-Path $env:VCToolsRedistDir "x64") -Directory -Filter "*.CRT" | Select-Object -First 1
if (-not $crt) { throw "VC++ runtime not found under $env:VCToolsRedistDir" }
foreach ($d in "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll") {
    Copy-Item (Join-Path $crt.FullName $d) $stage
}

# What is not staged has to be a part of Windows.
foreach ($dll in $needed.Keys | Where-Object { $_ -notmatch '^(api|ext)-ms-' -and -not (Test-Path (Join-Path $stage $_)) }) {
    $file = Get-Item (Join-Path $env:SystemRoot "System32\$dll") -ErrorAction SilentlyContinue
    if (-not $file -or $file.VersionInfo.CompanyName -notmatch '^Microsoft|^The ICU Project') { # Windows has its own ICU
        Write-Warning "$dll is not a part of Windows and not in this installer: SyncPlay will not start on PCs without it."
    }
}

# yt-dlp makes YouTube and other web pages play. Sites change often enough that an old one stops
# working, so a cached copy older than two weeks is refreshed (and kept if the download fails).
$ytDlp = Join-Path $PSScriptRoot "tools\yt-dlp.exe"
if (-not (Test-Path $ytDlp) -or (Get-Item $ytDlp).LastWriteTime -lt (Get-Date).AddDays(-14)) {
    New-Item -ItemType Directory -Path (Split-Path $ytDlp) -Force | Out-Null
    Write-Host "==> Downloading yt-dlp (kept in packaging\tools)" -ForegroundColor Cyan
    try {
        Invoke-WebRequest "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe" -OutFile "$ytDlp.new" -UseBasicParsing
        Move-Item "$ytDlp.new" $ytDlp -Force
        (Get-Item $ytDlp).LastWriteTime = Get-Date
    } catch {
        Remove-Item "$ytDlp.new" -ErrorAction SilentlyContinue
        if (-not (Test-Path $ytDlp)) { throw "yt-dlp could not be downloaded: $_" }
        Write-Warning "yt-dlp could not be refreshed ($_). Using the older copy."
    }
}
New-Item -ItemType Directory -Path (Join-Path $stage "tools") -Force | Out-Null
Copy-Item $ytDlp (Join-Path $stage "tools")

# Licences: ours, the texts kept in packaging\licenses, those vcpkg installed, and Qt's own list.
$licenses = Join-Path $stage "licenses"
Copy-Item (Join-Path $PSScriptRoot "licenses") $licenses -Recurse
Copy-Item (Join-Path $repo "LICENSE") (Join-Path $licenses "SyncPlay.txt")
foreach ($p in "libdatachannel", "libjuice", "usrsctp", "plog", "openssl", "opus", "speexdsp", "miniaudio", "miniupnpc", "nlohmann-json") {
    Copy-Item (Join-Path $vcpkg "share\$p\copyright") (Join-Path $licenses "$p.txt")
}
$parts = foreach ($module in "qtbase", "qtdeclarative", "qtsvg", "qtimageformats") {
    $sbom = Get-ChildItem (Join-Path $qt "sbom") -Filter "$module-*.spdx.json" | Select-Object -First 1
    if (-not $sbom) { throw "Qt's component list for $module is missing" }
    (Get-Content $sbom.FullName -Raw -Encoding UTF8 | ConvertFrom-Json).packages |
        Where-Object { $_.name -notmatch 'catch2|cmake|valgrind|linuxperf|kwin|xserverhelper|masm|Private$' } |
        Where-Object { $_.SPDXID -match '3rdparty' -and $_.SPDXID -notmatch 'system-3rdparty' -and $_.licenseConcluded -ne 'NOASSERTION' } |
        ForEach-Object {
            $name = $_.name -replace '^.*Attribution_', '' -replace '^Bundled', ''
            $by = if ($_.copyrightText -and $_.copyrightText -ne 'NOASSERTION') { "`r`n    " + ($_.copyrightText.Trim() -replace "`r?`n", "`r`n    ") }
            "$name $($_.versionInfo)`r`n    Licence: $($_.licenseConcluded)$by`r`n"
        }
}
@("Work of other projects inside the Qt libraries, from the component lists The Qt Company publishes",
  "with Qt. The licence texts are at https://spdx.org/licenses/ under the names given here.", "") + ($parts | Sort-Object -Unique) |
    Set-Content (Join-Path $licenses "Qt-components.txt") -Encoding UTF8

$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ("    {0} files, {1:N1} MB" -f (Get-ChildItem $stage -Recurse -File).Count, ($size / 1MB)) -ForegroundColor DarkGray

# --- 3. does it start on a PC that has none of our tools? ---
Write-Host "==> Starting the staged copy, hidden" -ForegroundColor Cyan
$check = Join-Path $dist "check"
if (Test-Path $check) { Remove-Item $check -Recurse -Force }
New-Item -ItemType Directory -Path $check -Force | Out-Null
# One start per group of screens, so a QML module that is missing shows up here and not at a user's.
$screens = "", "settings,toast", "room=host", "room=join", "player,tracks", "player,menu", "player,playlist", "player,theme=pop"
foreach ($screen in $screens) {
    $info = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $stage "SyncPlay.exe")
    $info.Arguments = if ($screen) { "--ui=$screen" } else { "" }
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $check
    $info.RedirectStandardError = $true
    $info.EnvironmentVariables["PATH"] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($n in @($info.EnvironmentVariables.Keys) | Where-Object { $_ -match '^(QT_|QML)' }) { $info.EnvironmentVariables.Remove($n) }
    $shot = Join-Path $check (($screen -replace '\W', '-') + "-shot.png")
    $info.EnvironmentVariables["SYNCPLAY_TEST"] = "1"
    $info.EnvironmentVariables["SYNCPLAY_DATA_DIR"] = $check
    $info.EnvironmentVariables["SYNCPLAY_SHOT"] = $shot
    $p = [System.Diagnostics.Process]::Start($info)
    $messages = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit(30000)) { $p.Kill(); throw "The staged copy did not finish ($screen)." }
    if ($p.ExitCode -ne 0 -or -not (Test-Path $shot)) { throw "The staged copy does not start ($screen, exit $($p.ExitCode)): $($messages.Result)" }
    if ($messages.Result -match 'is not installed|is not a type|not found|unavailable|Cannot load') { throw "Something is missing in the staged copy ($screen): $($messages.Result)" }
    if ($messages.Result) { Write-Host "    $screen : $($messages.Result.Trim())" -ForegroundColor DarkGray }
}

Remove-Item $check -Recurse -Force

# --- 4. compile the installer ---
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
          "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { $iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source }
if (-not $iscc) { throw "ISCC.exe (Inno Setup 6) not found. Install it with: winget install JRSoftware.InnoSetup" }
Write-Host "==> Compiling the installer" -ForegroundColor Cyan
& $iscc /Q "/DMyAppVersion=$Version" "/DStageDir=$stage" "/O$dist" (Join-Path $PSScriptRoot "SyncPlay.iss")
if ($LASTEXITCODE -ne 0) { throw "ISCC failed (exit $LASTEXITCODE)" }
$out = Get-Item (Join-Path $dist "SyncPlay-Setup-$Version.exe")
Write-Host ("==> {0}  {1:N1} MB" -f $out.FullName, ($out.Length / 1MB)) -ForegroundColor Green
