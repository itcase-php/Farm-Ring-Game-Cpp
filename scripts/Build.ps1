param([switch]$Game,[ValidateSet('Both','Debug','Release')][string]$Configuration='Both')
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
function Invoke-Checked([string]$Program,[string[]]$Arguments) {
    & $Program @Arguments
    if($LASTEXITCODE -ne 0) {throw "$Program failed: exit $LASTEXITCODE"}
}
if(-not (Get-Command cmake -ErrorAction SilentlyContinue)) {throw 'Install CMake 3.25+ and add it to PATH.'}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if(-not (Test-Path -LiteralPath $vswhere)) {throw 'Install Visual Studio 2022/2026 C++ Desktop tools and Windows SDK.'}
$version=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion
if(-not $version) {throw 'MSVC x64 tools not found.'}
$major=([version]$version.Trim()).Major
if($major -ge 18) {$generator='Visual Studio 18 2026'}
elseif($major -eq 17) {$generator='Visual Studio 17 2022'}
else {throw 'Visual Studio 2022 or newer is required.'}
$mode=if($Game) {'game'} else {'core'}
$buildRoot=Join-Path $projectRoot "out/build/$mode"
$app=if($Game) {'ON'} else {'OFF'}
$offline=if($Game) {'OFF'} else {'ON'}
#核心模式不需要贴图；完整模式先检查本地素材，缺少时由CMake给出导入提示。
$configureArguments=@('-S',$projectRoot,'-B',$buildRoot,'-G',$generator,
    "-DFARM_BUILD_APP=$app","-DFARM_OFFLINE=$offline",'-DBUILD_TESTING=ON',
    '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>')
#首次构建指定x64；已有预设缓存沿用原平台，避免两种入口互相覆盖缓存。
if(-not (Test-Path -LiteralPath (Join-Path $buildRoot 'CMakeCache.txt'))) {$configureArguments+=@('-A','x64')}
Invoke-Checked 'cmake' $configureArguments
$configs=if($Configuration -eq 'Both') {@('Debug','Release')} else {@($Configuration)}
foreach($config in $configs) {
    Invoke-Checked 'cmake' @('--build',$buildRoot,'--config',$config,'--parallel','8')
    Invoke-Checked 'ctest' @('--test-dir',$buildRoot,'-C',$config,'--output-on-failure')
}
