param([Parameter(Mandatory=$true)][string]$DeliveryZip)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$assetRoot=Join-Path $projectRoot 'assets'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive=[IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $DeliveryZip).Path)
try {
    $prefix='FarmDemo_Delivery/Source/assets/'
    if(-not ($archive.Entries | Where-Object {$_.FullName -eq ($prefix+'levels/level_1.json')})) {$prefix='FarmDemo_Delivery/Playable/assets/'}
    $level=$archive.GetEntry($prefix+'levels/level_1.json')
    if(-not $level) {throw 'This ZIP does not contain the expected FarmDemo assets.'}
    #关卡配置必须相同，防止导入旧资源包时覆盖公开仓库的当前规则。
    $stream=$level.Open();$memory=New-Object IO.MemoryStream
    try {$stream.CopyTo($memory);$packed=$memory.ToArray()} finally {$stream.Dispose();$memory.Dispose()}
    $local=[IO.File]::ReadAllBytes((Join-Path $assetRoot 'levels/level_1.json'))
    if([Convert]::ToBase64String($packed) -ne [Convert]::ToBase64String($local)) {throw 'Level config differs. Import cancelled before writing files.'}
    $resolvedRoot=[IO.Path]::GetFullPath($assetRoot)+[IO.Path]::DirectorySeparatorChar
    foreach($entry in $archive.Entries) {
        if(-not $entry.FullName.StartsWith($prefix) -or $entry.FullName.EndsWith('/')) {continue}
        $relative=$entry.FullName.Substring($prefix.Length)
        if($relative -eq 'levels/level_1.json') {continue}
        $target=[IO.Path]::GetFullPath((Join-Path $assetRoot $relative))
        if(-not $target.StartsWith($resolvedRoot,[StringComparison]::OrdinalIgnoreCase)) {throw 'Archive entry is outside the assets folder.'}
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$target,$true)
    }
} finally {$archive.Dispose()}
Write-Host 'Local assets imported. They remain ignored by Git.'
