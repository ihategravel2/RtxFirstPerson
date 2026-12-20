# Windows x64. This only builds files. It never changes a Minecraft instance.
[CmdletBinding()]
param(
    [string]$SafetyHookDir = '',
    [string]$SdkRoot = (Join-Path $PSScriptRoot 'sdk'),
    [string]$Packages = (Join-Path $env:USERPROFILE 'AppData\Local\.xmake\packages'),
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build'),
    [string]$OutputDir = (Join-Path $PSScriptRoot 'bin\RtxFirstPerson'),
    [string]$ClangCl = (Join-Path $env:ProgramFiles 'LLVM\bin\clang-cl.exe')
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Resolve-BuildInput([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Missing build dependency $Path" }
    return (Resolve-Path -LiteralPath $Path).Path
}

if (!$SafetyHookDir) {
    $archive = Resolve-BuildInput "$PSScriptRoot\vendor\safetyhook-amalgamated-zydis.zip"
    if ((Get-FileHash -LiteralPath $archive).Hash -ne 'B2389535B819C75CD06C185FABC924C19D95075C46AD4DEF887B0AA0E0010827') { throw 'Unexpected SafetyHook source archive' }
    $SafetyHookDir = Join-Path $BuildDir 'safetyhook'
    Expand-Archive -LiteralPath $archive -DestinationPath $SafetyHookDir -Force
}
if (Test-Path -LiteralPath "$SafetyHookDir\amalgamated-dist\safetyhook.hpp") {
    $SafetyHookDir = Join-Path $SafetyHookDir 'amalgamated-dist'
}
$SafetyHookDir = (Resolve-Path -LiteralPath $SafetyHookDir).Path
$safetyCpp = Resolve-BuildInput "$SafetyHookDir\safetyhook.cpp"
$zydisC = Resolve-BuildInput "$SafetyHookDir\Zydis.c"
$modCpp = Resolve-BuildInput "$PSScriptRoot\src\Mod.cpp"
$rendererCpp = Resolve-BuildInput "$PSScriptRoot\src\Renderer.cpp"
$ClangCl = Resolve-BuildInput $ClangCl
$llLib = Resolve-BuildInput "$SdkRoot\imports-client\LeviLamina.lib"
$llSrc = (Resolve-Path -LiteralPath "$SdkRoot\LeviLamina-26.60.9\src").Path
$includes = @("/imsvc$llSrc", "/imsvc$llSrc-client")
# Pin the LL 26.60 SDK's header dependencies. Only the loader uses these.
foreach ($dep in @(
    'concurrentqueue\v1.0.4', 'debug_assert\v1.3.4', 'entt\v4.0.0', 'expected-lite\v0.8.0',
    'fmt\11.2.0', 'glm\1.0.1', 'gsl\v4.2.0', 'leveldb\1.23', 'magic_enum\v0.9.7',
    'nlohmann_json\v3.12.0', 'parallel-hashmap\v2.0.0', 'pcg_cpp\v1.0.0', 'pfr\2.1.1',
    'rapidjson\2025.02.05', 'stb\2025.03.14', 'type_safe\v0.2.4'
)) {
    $header = Get-ChildItem -Directory -Path "$Packages\$($dep[0])\$dep\*\include" | Sort-Object FullName | Select-Object -First 1
    if (!$header) { throw "Missing Xmake headers for $dep" }
    $includes += "/imsvc$($header.FullName)"
    $pkgName = $dep.Split('\')[0]
    if ($pkgName -eq 'concurrentqueue') { $includes += "/imsvc$($header.FullName)\concurrentqueue\moodycamel" }
    if ($pkgName -eq 'stb') { $includes += "/imsvc$($header.FullName)\stb" }
}

$vswhere = Resolve-BuildInput (Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe')
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Microsoft Visual C++ x64 build tools required' }
$vcvars = Resolve-BuildInput "$vs\VC\Auxiliary\Build\vcvars64.bat"
$vcEnv = & $env:ComSpec /d /c ('call "{0}" >nul && set' -f $vcvars)
if ($LASTEXITCODE) { throw 'Could not initialize MSVC' }
$build = (New-Item -ItemType Directory -Force -Path $BuildDir).FullName
$out = (New-Item -ItemType Directory -Force -Path $OutputDir).FullName
$savedEnv = @{}
Push-Location -LiteralPath $build
try {
    # Keep local checkout paths out of compiler-generated file names in the DLL.
    $safetyCpp = Resolve-Path -LiteralPath $safetyCpp -Relative
    $zydisC = Resolve-Path -LiteralPath $zydisC -Relative
    $modCpp = Resolve-Path -LiteralPath $modCpp -Relative
    $rendererCpp = Resolve-Path -LiteralPath $rendererCpp -Relative
    foreach ($line in $vcEnv) {
        if ($line -match '^([^=]+)=(.*)$') {
            $name = $Matches[1]
            $savedEnv[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
            [Environment]::SetEnvironmentVariable($name, $Matches[2], 'Process')
        }
    }
    $common = @('/nologo', '/c', '/MD', '/O2', '/utf-8', '/bigobj', '/DNOMINMAX', '/DUNICODE', '/D_UNICODE')
    # The amalgamated Zydis.h uses empty definitions of these flags.
    $hook = @("/I$SafetyHookDir", '/DZYDIS_STATIC_BUILD=', '/DZYCORE_STATIC_BUILD=')

    & $ClangCl @common /EHsc /std:c++20 /DLL_PLAT_C /D_HAS_CXX23=1 /DENTT_PACKED_PAGE=128 /DENTT_SPARSE_PAGE=4096 /DENTT_NO_MIXIN -Wno-microsoft-cast -Wno-invalid-offsetof @includes /FoMod.obj $modCpp
    if ($LASTEXITCODE) { throw 'LeviLamina loader build failed' }
    & cl.exe @common @hook /TC /std:c17 /FoZydis.obj $zydisC
    if ($LASTEXITCODE) { throw 'Zydis build failed' }
    & cl.exe @common @hook /EHsc /std:c++latest /Fosafetyhook.obj $safetyCpp
    if ($LASTEXITCODE) { throw 'SafetyHook build failed' }
    & cl.exe @common @hook /EHsc /std:c++latest /W4 /FoRenderer.obj $rendererCpp
    if ($LASTEXITCODE) { throw 'Renderer build failed' }
    & link.exe /nologo /DLL /MACHINE:X64 /INCREMENTAL:NO /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /OUT:RtxFirstPerson.dll Mod.obj Renderer.obj safetyhook.obj Zydis.obj $llLib
    if ($LASTEXITCODE) { throw 'RtxFirstPerson link failed' }
    Copy-Item -LiteralPath "$build\RtxFirstPerson.dll", "$PSScriptRoot\manifest.json" -Destination $out
    Copy-Item -LiteralPath "$PSScriptRoot\vendor\ThirdPartyNotices.txt" -Destination $out
    Write-Host "Built $out\RtxFirstPerson.dll"
} finally {
    Pop-Location
    foreach ($name in $savedEnv.Keys) {
        [Environment]::SetEnvironmentVariable($name, $savedEnv[$name], 'Process')
    }
}
