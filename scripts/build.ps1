# Compila LightCut.exe y LightCut-tests.exe. Solo recompila lo que cambió, en paralelo.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    if (Test-Path 'C:\msys64\ucrt64\bin\g++.exe') { $env:PATH = "C:\msys64\ucrt64\bin;$env:PATH" }
    else { throw 'No se encontro g++. Instala MSYS2 con mingw-w64-ucrt-x86_64-gcc.' }
}
$common = '-std=c++17 -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables ' +
    '-D_GLIBCXX_ASSERTIONS -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008 -Wall -Wextra -Werror'
# GCC 15.2 falla con particiones de LTO; con una sola compila bien.
$lto = '-flto -flto-partition=one'
$obj = 'build\obj'
New-Item -ItemType Directory -Force $obj | Out-Null

$app = @(Get-ChildItem src\*.cpp) + @(Get-ChildItem src\core, src\platform, src\ui -Filter *.cpp)
$tests = @(Get-ChildItem src\tests\test_main.cpp)
$newestHeader = (Get-ChildItem src -Recurse -Filter *.h | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc
$self = (Get-Item $PSCommandPath).LastWriteTimeUtc
if ($self -gt $newestHeader) { $newestHeader = $self }

$jobs = @()
function Start-Compile($src, $out, $flags) {
    if ((Test-Path $out) -and ((Get-Item $out).LastWriteTimeUtc -gt $src.LastWriteTimeUtc) -and ((Get-Item $out).LastWriteTimeUtc -gt $newestHeader)) { return }
    $p = New-Object Diagnostics.Process
    $p.StartInfo.FileName = 'g++'
    $p.StartInfo.Arguments = "$common $flags -c `"$($src.FullName)`" -o `"$out`""
    $p.StartInfo.UseShellExecute = $false
    $p.StartInfo.RedirectStandardError = $true
    $p.StartInfo.WorkingDirectory = $root
    [void]$p.Start()
    $script:jobs += , @($p, $p.StandardError.ReadToEndAsync(), $src.Name)
}
$appObj = @(); $testObj = @()
foreach ($f in $app) { $o = "$obj\$($f.BaseName).o"; $appObj += $o; Start-Compile $f $o "$lto -municode" }
foreach ($f in @(Get-ChildItem src\core -Filter *.cpp) + @(Get-Item src\ui\strings.cpp, src\platform\file.cpp, src\platform\export_job.cpp, src\platform\sound_encoder.cpp, src\platform\media.cpp) + $tests) {
    $o = "$obj\t_$($f.BaseName).o"; $testObj += $o; Start-Compile $f $o ''
}
$bad = $false
foreach ($j in $jobs) {
    $j[0].WaitForExit()
    if ($j[0].ExitCode) { $bad = $true; Write-Host "== $($j[2])"; Write-Host $j[1].Result }
}
if ($bad) { exit 1 }

& windres -c 65001 -I src resources\LightCut.rc -o "$obj\res.o"
if ($LASTEXITCODE) { exit 1 }
$link = '-Wl,--gc-sections -static -s'.Split(' ')
$libs = '-lole32 -loleaut32 -luuid -lshell32 -lshlwapi -lgdi32 -luser32 -ladvapi32'.Split(' ')
& g++ -Os $lto.Split(' ') -fno-exceptions -fno-rtti -municode -mwindows "-specs=$PSScriptRoot\no-default-manifest.specs" $appObj "$obj\res.o" -o build\LightCut.exe $link $libs
if ($LASTEXITCODE) { exit 1 }
& g++ $testObj -o build\LightCut-tests.exe $link $libs
if ($LASTEXITCODE) { exit 1 }

# Limites del proyecto: tamano y solo DLL de Windows.
$size = (Get-Item build\LightCut.exe).Length
Write-Host "LightCut.exe: $([math]::Round($size / 1KB)) KB"
if ($size -gt 500KB) { Write-Host 'error: supera 500 KB'; exit 1 }
$dlls = & objdump -p build\LightCut.exe | Select-String 'DLL Name: (.+)' | ForEach-Object { $_.Matches[0].Groups[1].Value.Trim() }
$foreign = $dlls | Where-Object { $_ -notmatch '^(api-ms-win-crt-.+|kernel32|user32|gdi32|shell32|shlwapi|ole32|oleaut32|advapi32)(\.dll)$' }
if ($foreign) { Write-Host "error: DLL no permitidas: $foreign"; exit 1 }
