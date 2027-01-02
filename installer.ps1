param([string]$Compiler = 'ISCC.exe')
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not (Get-Command $Compiler -ErrorAction SilentlyContinue)) {
    $Compiler = Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'
    if (-not (Test-Path -LiteralPath $Compiler)) {
        $Compiler = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'
    }
}
$Compiler = (Get-Command $Compiler).Source
$out = New-Item -ItemType Directory -Force .deps\installer
$setup = Join-Path $out.FullName 'MicrosoftEdgeWebview2Setup.exe'
if (-not (Test-Path -LiteralPath $setup)) {
    & curl.exe --fail --silent --show-error --location --proto '=https' --max-time 120 'https://go.microsoft.com/fwlink/p/?LinkId=2124703' -o $setup
    if ($LASTEXITCODE) { throw 'Could not download the WebView2 bootstrapper' }
}
$signature = Get-AuthenticodeSignature -LiteralPath $setup
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,' -or
    (Get-Item -LiteralPath $setup).VersionInfo.OriginalFilename -ne 'MicrosoftEdgeUpdateSetup.exe') {
    throw 'Unexpected WebView2 bootstrapper'
}

$catalog = Select-String -Path src\catalog.h -Pattern '^\s*\{Action::\w+,\s*"(\w+)"' |
    ForEach-Object { $_.Matches[0].Groups[1].Value }
$folders = Get-ChildItem -LiteralPath dist\Extensions -Force | ForEach-Object { $_.Name }
if (Compare-Object $catalog $folders) { throw 'The packaged extensions do not match the catalog' }
foreach ($name in $catalog) {
    if (-not (Test-Path -LiteralPath "dist\Extensions\$name\manifest.json")) { throw "Missing $name manifest" }
}

$root = (Resolve-Path dist).Path
$files = 'Brume.exe','WebView2Loader.dll','GUIDE.md','lz4-LICENSE.txt','yyjson-LICENSE.txt',
         'WebView2-LICENSE.txt','WebView2-NOTICE.txt' | ForEach-Object { Join-Path $root $_ }
$files += Get-ChildItem -LiteralPath "$root\Extensions","$root\PDF","$root\Translation" -Recurse -File -Force |
    Select-Object -ExpandProperty FullName | Sort-Object
Get-FileHash -Algorithm SHA256 -LiteralPath $files | ForEach-Object {
    $name = $_.Path.Substring($root.Length + 1)
    $dir = [IO.Path]::GetDirectoryName($name).Replace('{','{{')
    if ($dir) { $dir = '\' + $dir }
    'Source: "dist\' + $name + '"; DestDir: "{app}' + $dir + '"; Flags: ignoreversion; Check: NeedsFile(''' + $_.Hash + ''')'
} | Set-Content -LiteralPath "$out\payload.iss" -Encoding UTF8

$icon = [IO.File]::ReadAllBytes("$PSScriptRoot\src\brume.ico")
# A 256px PNG frame has zero in both size bytes of its ICO directory entry.
$frames = [BitConverter]::ToUInt16($icon, 4)
for ($entry = 6; $entry -lt 6 + 16 * $frames; $entry += 16) {
    if ([BitConverter]::ToUInt16($icon, $entry) -eq 0) { break }
}
if ($entry -ge 6 + 16 * $frames) { throw 'Missing 256px Brume icon' }
$size = [BitConverter]::ToUInt32($icon, $entry + 8)
$offset = [BitConverter]::ToUInt32($icon, $entry + 12)
[IO.File]::WriteAllBytes("$out\logo.png", $icon[$offset..($offset + $size - 1)])

Add-Type -AssemblyName System.Drawing
$photo = [Drawing.Bitmap]::new("$PSScriptRoot\src\alpine.png")
$panel = $photo.Clone([Drawing.Rectangle]::new(768, 41, 492, 942), $photo.PixelFormat)
try {
    $panel.Save("$out\alpine.png", [Drawing.Imaging.ImageFormat]::Png)
} finally {
    $panel.Dispose()
    $photo.Dispose()
}

& $Compiler /Q installer.iss
if ($LASTEXITCODE) { throw 'Failed to build the installer' }
Get-FileHash -LiteralPath "$out\Brume-Setup-x64.exe"
