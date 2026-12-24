# Builds dist\GeoSzkic (portable folder) and dist\GeoSzkic-Setup.exe on Windows.
# Needs Visual Studio 2022 (C++), Qt 6 for MSVC with its bin folder in PATH, vcpkg and Inno Setup 6.
param([string]$Vcpkg = $env:VCPKG_INSTALLATION_ROOT, [switch]$SkipTests)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

function Run {
    $exe, $rest = $args
    & $exe @rest
    if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
}

# PROJ without network and TIFF support: the program only needs the projection maths
$triplet = 'x64-windows-release'
Run "$Vcpkg\vcpkg.exe" install 'proj[core]' "--triplet=$triplet" "--host-triplet=$triplet"

Run cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" "-DVCPKG_TARGET_TRIPLET=$triplet" "-DVCPKG_HOST_TRIPLET=$triplet"
Run cmake --build build --config Release --parallel
if (-not $SkipTests) {
    & ctest --test-dir build -C Release --output-on-failure --timeout 180
    if ($LASTEXITCODE -ne 0) {
        # ctest does not always catch the output on Windows, so the tests write it to a file
        $env:PATH = "$PWD\build\Release;$env:PATH"
        foreach ($t in 'core_test', 'ui_test') {
            & "build\Release\$t.exe" -o "$t.txt,txt"
            Get-Content "$t.txt" | Select-String -Pattern 'FAIL|XPASS|Actual|Expected|Loc:|Totals' | ForEach-Object { $_.Line }
            Remove-Item "$t.txt"
        }
        throw 'Tests failed'
    }
}

$app = 'dist\GeoSzkic'
if (Test-Path $app) { Remove-Item $app -Recurse -Force }
New-Item $app -ItemType Directory -Force | Out-Null
Copy-Item build\Release\GeoSzkic.exe, build\Release\*.dll $app
Copy-Item examples $app -Recurse
Copy-Item packaging\THIRD_PARTY.txt $app
Run windeployqt --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime "$app\GeoSzkic.exe"

# Visual C++ runtime next to the program, so nothing else has to be installed
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory | Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw 'Visual C++ runtime not found' }
Copy-Item "$($crt.FullName)\*.dll" $app

$version = (Select-String -Path CMakeLists.txt -Pattern 'project\(GeoSzkic VERSION ([\d.]+)').Matches[0].Groups[1].Value
# The icon carries the version number
if ((Get-Content packaging\icon\icon.svg -Raw) -notlike ('*>' + ($version -replace '\.\d+$', '') + '</text>*')) { throw 'The icon shows another version: run packaging/icon/make_icon.py' }
$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
if (-not (Test-Path $iscc)) { throw 'Inno Setup 6 not found' }
Run $iscc "/DAppVersion=$version" packaging\installer.iss
Write-Host 'Done: dist\GeoSzkic-Setup.exe'
