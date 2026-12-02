# Build C4Trainer.exe (x64, static CRT so it runs under Proton without redistributables).
# Drawing uses GDI+ (flat dark theme, system font).
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$here = $PSScriptRoot
$out = Join-Path $here 'bin'
New-Item -ItemType Directory -Force $out | Out-Null
$cmd = "`"$vcvars`" >nul && cd /d `"$here`" && cl /nologo /utf-8 /O2 /MT /EHsc /W3 /DUNICODE /D_UNICODE C4Trainer.cpp /Fo`"$out\\`" /Fe`"$out\C4Trainer.exe`" /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib gdiplus.lib ole32.lib"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Get-Item "$out\C4Trainer.exe" | Select-Object FullName, Length, LastWriteTime
