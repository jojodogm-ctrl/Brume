$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Run this installation test on a disposable hosted runner' }
Set-Location -LiteralPath (Split-Path $PSScriptRoot)
$setup = (Resolve-Path .deps\installer\Brume-Setup-x64.exe).Path
$root = (New-Item -ItemType Directory -Path "$env:RUNNER_TEMP\Brume setup test").FullName
$version = (Get-Content VERSION -Raw).Trim()

function Test-Setup([string]$name, [string]$mode, [string[]]$options) {
    $log = "$root\$name.log"
    & $setup /VERYSILENT /SUPPRESSMSGBOXES /NORESTART "/LOG=$log" @options | Out-Null
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $log -SimpleMatch "Brume: $mode" -Quiet)) {
        Get-Content -LiteralPath $log -Tail 16
        throw "Unexpected setup result for $name"
    }
}

$app = "$root\Installed"
Test-Setup 'fresh' 'fresh install' @("/DIR=$app",'/TASKS=desktopicon')
$associations = 'HKCU:\Software\Clients\StartMenuInternet\Brume\Capabilities\FileAssociations'
$pdf = 'HKCU:\Software\Classes\Brume.PDF'
if ((Get-ItemPropertyValue $associations '.pdf') -ne 'Brume.PDF' -or
    (Get-Item "$pdf\shell\open\command").GetValue('') -ne ('"' + $app + '\Brume.exe" "%1"') -or
    (Get-Item "$pdf\DefaultIcon").GetValue('') -ne ('"' + $app + '\Brume.exe",-2') -or
    (Get-Item 'HKCU:\Software\Classes\Brume.HTML\DefaultIcon').GetValue('') -ne ('"' + $app + '\Brume.exe",0') -or
    (Get-Item 'HKCU:\Software\Classes\.pdf\OpenWithProgids').GetValueNames() -notcontains 'Brume.PDF') {
    throw 'Missing PDF association'
}
foreach ($file in 'PDF\LICENSE','PDF\web\viewer.html','PDF\web\brume.js','PDF\build\pdf.worker.mjs') {
    if (!(Test-Path -LiteralPath "$app\$file")) { throw "Missing $file" }
}
$shortcut = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'Brume.lnk'
if (!(Test-Path -LiteralPath $shortcut) -or !(Test-Path -LiteralPath "$app\unins000.dat")) {
    throw 'Missing shortcut or uninstaller'
}

Add-Type -OutputAssembly "$root\old.exe" -OutputType WindowsApplication -TypeDefinition @'
[assembly: System.Reflection.AssemblyFileVersion("1.0.0.0")]
public class Brume { public static void Main() {} }
'@
$stamp = [DateTime]::UtcNow.Date.AddYears(-1)
$manifest = 'Extensions\Volume\manifest.json'
foreach ($file in @($shortcut,"$app\$manifest","$app\WebView2Loader.dll")) {
    [IO.File]::SetLastWriteTimeUtc($file, $stamp)
}
Copy-Item -LiteralPath "$root\old.exe" -Destination "$app\Brume.exe" -Force
$data = [IO.File]::ReadAllBytes("$app\GUIDE.md")
$data[0] = $data[0] -bxor 1
[IO.File]::WriteAllBytes("$app\GUIDE.md", $data)
Remove-Item -LiteralPath "$app\lz4-LICENSE.txt"
Test-Setup 'upgrade' "update 1.0.0 to $version" @()
foreach ($file in @('Brume.exe','GUIDE.md','lz4-LICENSE.txt')) {
    if ((Get-FileHash -LiteralPath "$app\$file").Hash -ne (Get-FileHash -LiteralPath "dist\$file").Hash) {
        throw "Could not restore $file"
    }
}

Remove-Item -LiteralPath "$app\yyjson-LICENSE.txt"
Test-Setup 'repair' "repair $version" @("/DIR=$app")
if (!(Test-Path -LiteralPath "$app\yyjson-LICENSE.txt")) { throw 'Repair did not restore missing file' }
foreach ($file in @($shortcut,"$app\$manifest","$app\WebView2Loader.dll")) {
    if ([IO.File]::GetLastWriteTimeUtc($file) -ne $stamp) {
        Select-String -Path "$root\upgrade.log","$root\repair.log" -SimpleMatch $file
        throw "Rewrote unchanged file $file"
    }
}

$portable = (New-Item -ItemType Directory -Path "$root\Portable").FullName
Copy-Item -LiteralPath "$root\old.exe" -Destination "$portable\Brume.exe"
Test-Setup 'portable' "update 1.0.0 to $version" @("/DIR=$portable",'/PORTABLE=1')
if ((Get-Item "$portable\Brume.exe").VersionInfo.ProductVersion -ne $version -or
    (Test-Path -LiteralPath "$portable\unins000.dat")) { throw 'Portable update changed installation mode' }
Add-Type -OutputAssembly "$root\newer.exe" -OutputType WindowsApplication -TypeDefinition @'
[assembly: System.Reflection.AssemblyFileVersion("100.0.0.0")]
public class NewerBrume { public static void Main() {} }
'@
foreach ($dir in @($app,$portable)) {
    $log = "$root\downgrade-$(Split-Path -Leaf $dir).log"
    $options = @("/DIR=$dir")
    if ($dir -eq $portable) { $options += '/PORTABLE=1' }
    Copy-Item -LiteralPath "$root\newer.exe" -Destination "$dir\Brume.exe" -Force
    Set-Content -LiteralPath "$dir\GUIDE.md" -Value 'Newer version'
    $before = (Get-FileHash -LiteralPath "$dir\Brume.exe","$dir\GUIDE.md").Hash
    & $setup /VERYSILENT /SUPPRESSMSGBOXES /NORESTART "/LOG=$log" @options | Out-Null
    if (!$LASTEXITCODE -or !(Select-String -Path $log -SimpleMatch 'Brume: blocked downgrade' -Quiet)) {
        throw 'Setup did not reject an older release'
    }
    $after = (Get-FileHash -LiteralPath "$dir\Brume.exe","$dir\GUIDE.md").Hash
    if (Compare-Object $before $after) { throw 'Downgrade modified installed files' }
}
Write-Output 'Fresh install, selective update, repair, portable update and downgrade protection passed'
exit 0
