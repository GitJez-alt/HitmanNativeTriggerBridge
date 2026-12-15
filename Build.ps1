$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
Start-Transcript -Path (Join-Path $PSScriptRoot 'build-log.txt') -Force
$exitCode = 0
try {
    $package = Join-Path $PSScriptRoot 'DevPkg-ZHMModSDK.zip'
    if (!(Test-Path 'sdk\include\IPluginInterface.h')) {
        if (!(Test-Path $package)) { throw 'Copy DevPkg-ZHMModSDK.zip next to Build.cmd first.' }
        Expand-Archive -LiteralPath $package -DestinationPath 'sdk' -Force
    }
    if (!(Select-String -Path 'sdk\include\ModSDKVersion.h' -Pattern 'ZHMMODSDK_VER "4\.2\.1"' -Quiet)) {
        throw 'This prototype expects SDK 4.2.1.'
    }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (!(Test-Path $vswhere)) { throw 'Install Visual Studio 2022 Build Tools with Desktop development with C++ and CMake tools.' }
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'MSVC x64 compiler not found. Install Desktop development with C++.' }
    $cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    if (!(Test-Path $cmake)) {
        $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
        if (!$cmd) { throw 'CMake tools for Windows not installed.' }
        $cmake = $cmd.Source
    }
    & $cmake -S . -B build -A x64
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
    & $cmake --build build --config Release
    if ($LASTEXITCODE -ne 0) { throw 'CMake build failed.' }
    if (!(Test-Path 'build\Release\HitmanNativeTriggerBridge.dll')) { throw 'Expected DLL not found.' }
    & '.\build\Release\CodecTest.exe'
    if ($LASTEXITCODE -ne 0) { throw 'Native command encoder self-test failed.' }
    Write-Host 'Build succeeded. DLL: build\Release\HitmanNativeTriggerBridge.dll'
    Write-Host 'Nothing has been copied into your game.'
} catch {
    Write-Host $_ -ForegroundColor Red
    $exitCode = 1
} finally {
    Stop-Transcript
}
exit $exitCode
