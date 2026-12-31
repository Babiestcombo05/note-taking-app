# Builds and packages NoteApp as a 100% self-contained portable Windows x64 ZIP.
# Run from the repository root:
#   powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
if ($env:MSYS2_BIN -and (Test-Path $env:MSYS2_BIN)) {
    $msysBin = $env:MSYS2_BIN
} elseif (Test-Path "C:\msys64\ucrt64\bin\windeployqt6.exe") {
    $msysBin = "C:\msys64\ucrt64\bin"
} else {
    $cmd = Get-Command windeployqt6.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        $msysBin = Split-Path -Parent $cmd.Source
    } else {
        throw "Could not locate MSYS2 UCRT64 bin directory (windeployqt6.exe not found)."
    }
}
$buildDir = Join-Path $repoRoot "build-release"
$distRoot = Join-Path $repoRoot "dist"
$appDir   = Join-Path $distRoot "NoteApp"
$zipPath  = Join-Path $distRoot "NoteApp-Windows-x64.zip"

$env:PATH = "$msysBin;" + $env:PATH

Write-Host "==> 1/5 Building Release binary..."
if (-not (Test-Path $buildDir)) {
    cmake -S $repoRoot -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
}
cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw "Release build failed." }

$exeSrc = Join-Path $buildDir "NoteApp.exe"
if (-not (Test-Path $exeSrc)) { throw "NoteApp.exe not found at $exeSrc" }

Write-Host "==> 2/5 Preparing staging folder ($appDir)..."
if (Test-Path $appDir) { Remove-Item -Recurse -Force $appDir }
New-Item -ItemType Directory -Force -Path $appDir | Out-Null
Copy-Item $exeSrc (Join-Path $appDir "NoteApp.exe")

Write-Host "==> 3/5 Running windeployqt6..."
& (Join-Path $msysBin "windeployqt6.exe") `
    --release `
    --no-translations `
    --no-opengl-sw `
    --no-system-d3d-compiler `
    --no-compiler-runtime `
    (Join-Path $appDir "NoteApp.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt6 failed." }

Write-Host "==> 4/5 Resolving all transitive MSYS2 UCRT64 DLL dependencies..."
$objdump = Join-Path $msysBin "objdump.exe"
$scanned = New-Object System.Collections.Generic.HashSet[string] ([System.StringComparer]::OrdinalIgnoreCase)
$queue   = New-Object System.Collections.Generic.Queue[string]

Get-ChildItem -Path $appDir -Recurse -Include *.exe, *.dll | ForEach-Object {
    $queue.Enqueue($_.FullName)
}

$copiedExtra = 0
while ($queue.Count -gt 0) {
    $cur = $queue.Dequeue()
    if (-not $scanned.Add($cur)) { continue }

    $lines = & $objdump -p $cur 2>$null | Select-String "DLL Name:"
    foreach ($m in $lines) {
        $dllName = ($m.Line -replace '.*DLL Name:\s*', '').Trim()
        if ([string]::IsNullOrWhiteSpace($dllName)) { continue }

        $destDll = Join-Path $appDir $dllName
        if (Test-Path $destDll) {
            if (-not $scanned.Contains($destDll)) { $queue.Enqueue($destDll) }
            continue
        }

        # Only copy DLLs that live in MSYS2 UCRT64 (Windows OS system DLLs are skipped automatically).
        $srcDll = Join-Path $msysBin $dllName
        if (Test-Path $srcDll) {
            Copy-Item $srcDll $destDll
            $copiedExtra++
            $queue.Enqueue($destDll)
        }
    }
}
Write-Host "    Copied $copiedExtra MSYS2 runtime & transitive DLLs."

# Include quick user-friendly README inside the portable package.
$readmeContent = @"
NoteApp (Portable Windows x64)
==============================

How to run:
1. Extract this entire folder anywhere you like (for example C:\Apps\NoteApp or your Desktop).
2. Double-click NoteApp.exe to start!
   (Keep all the .dll files and subfolders next to NoteApp.exe.)

Optional:
- Right-click NoteApp.exe -> "Pin to taskbar" or "Create shortcut" for 1-click access.
- Your notes are stored by default in Documents\NoteApp (or any OneDrive / Google Drive / Dropbox folder you choose inside the app).
"@
Set-Content -Path (Join-Path $appDir "README.txt") -Value $readmeContent -Encoding UTF8

Write-Host "==> 5/5 Creating portable ZIP ($zipPath)..."
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
Compress-Archive -Path $appDir -DestinationPath $zipPath -CompressionLevel Optimal

$zipInfo = Get-Item $zipPath
$fileCount = (Get-ChildItem -Path $appDir -Recurse -File).Count
Write-Host ("==> Done! {0} files packaged -> {1} ({2:N1} MB)" -f $fileCount, $zipPath, ($zipInfo.Length / 1MB))
