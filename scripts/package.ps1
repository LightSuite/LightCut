# Arma en build\dist el ZIP portable y el .exe suelto, cada uno con su SHA-256. -Tag comprueba que coincida con app_version.h.
param([string]$Tag)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot -Parent)
if ((Get-Content src\app_version.h -Raw) -notmatch 'LIGHTCUT_VERSION_ANSI\s+"([^"]+)"') { throw 'No se pudo leer la version' }
$version = $Matches[1]
if ($Tag -and $Tag -ne "v$version") { throw "La etiqueta $Tag no coincide con la version $version" }
if (-not (Test-Path build\LightCut.exe)) { throw 'Falta build\LightCut.exe: ejecuta scripts\build.bat' }
$dist = 'build\dist'
New-Item -ItemType Directory -Force $dist | Out-Null
$zip = "$dist\LightCut-v$version-win64.zip"
Compress-Archive -Path build\LightCut.exe, README.md, LICENSE, NOTICE.md -DestinationPath $zip -Force
Copy-Item build\LightCut.exe $dist -Force
foreach ($file in $zip, "$dist\LightCut.exe") {
    $hash = (Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText("$PWD\$file.sha256", "$hash  $(Split-Path $file -Leaf)`n")
    "$hash  $file"
}
