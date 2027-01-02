param(
    [string]$Compiler = 'g++.exe',
    [switch]$Test,
    [switch]$BenchmarkMsn
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not (Get-Command $Compiler -ErrorAction SilentlyContinue)) {
    $Compiler = Join-Path $env:USERPROFILE 'tools\mingw64\bin\g++.exe'
}
$bin = Split-Path (Get-Command $Compiler).Source
$env:Path = "$bin;$env:Path"
New-Item -ItemType Directory -Force .deps, dist | Out-Null
$release = (Get-Content -LiteralPath VERSION -Raw).Trim()
if ($release -notmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}$' -or
    ($release.Split('.') | Where-Object { [int]$_ -gt 65535 })) { throw 'Invalid release version' }
@(
    "#define BRUME_VERSION_RES $($release.Replace('.',',')),0"
    "#define BRUME_VERSION `"$release`""
    "#define BRUME_VERSION_W L`"$release`""
) | Set-Content -LiteralPath .deps/brume-version.h -Encoding Ascii
$manifest = [IO.File]::ReadAllText("$PSScriptRoot/src/brume.manifest").Replace('@VERSION@',$release)
[IO.File]::WriteAllText("$PSScriptRoot/.deps/brume.app.manifest",$manifest)
$version = '1.0.4402.50'
$hash = 'CE932A5FC2E49A050839434EEC3D31F8FF0B7CB8E2FFCC79CB541B256F4B1F2B'
$archive = '.deps\webview2.zip'
if (-not (Test-Path $archive)) {
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg" -OutFile $archive
}
if ((Get-FileHash $archive).Hash -ne $hash) { throw 'Unexpected WebView2 SDK checksum' }
$loader = 'runtimes/win-x64/native/WebView2Loader.dll'
tar.exe -xf $archive -C .deps build/native/include/WebView2.h $loader LICENSE.txt NOTICE.txt
if ($LASTEXITCODE) { throw 'Could not extract WebView2 SDK' }
Copy-Item ".deps/$loader" dist
Copy-Item .deps/LICENSE.txt dist/WebView2-LICENSE.txt
Copy-Item .deps/NOTICE.txt dist/WebView2-NOTICE.txt
Copy-Item -LiteralPath GUIDE.md -Destination dist

$pdfVersion = '6.5.438'
$pdf = ".deps/pdfjs-$pdfVersion.zip"
if (-not (Test-Path -LiteralPath $pdf)) {
    & curl.exe --fail --silent --show-error --location --proto '=https' --max-time 120 "https://github.com/mozilla/pdf.js/releases/download/v$pdfVersion/pdfjs-$pdfVersion-dist.zip" -o $pdf
    if ($LASTEXITCODE) { throw 'Could not download PDF.js' }
}
if ((Get-FileHash -LiteralPath $pdf).Hash -ne 'FCBE9BA21D9911843E3502ADC178A7F549A524A4055F887BEDC942E5490C6BA1') {
    throw 'Unexpected PDF.js checksum'
}
New-Item -ItemType Directory -Force dist/PDF | Out-Null
tar.exe -xf $pdf -C dist/PDF --exclude '*.map' --exclude '*.pdf' --exclude 'pdf.sandbox.mjs' LICENSE build web
if ($LASTEXITCODE) { throw 'Could not extract PDF.js' }
$viewer = "$PSScriptRoot/dist/PDF/web/viewer.html"
$html = [IO.File]::ReadAllText($viewer)
if (!$html.Contains('<title>PDF.js viewer</title>') -or !$html.Contains('</head>')) { throw 'Unexpected PDF.js viewer' }
$html = $html.Replace('<title>PDF.js viewer</title>','<title>PDF - Brume</title>').Replace("connect-src *","connect-src 'self'")
$html = $html.Replace('</head>','<link rel="stylesheet" href="brume.css" /><script src="brume.js"></script></head>')
[IO.File]::WriteAllText($viewer,$html)
Copy-Item -Path 'src/pdf/brume.*' -Destination 'dist/PDF/web'

function Get-TranslationFile($name, $url, $hash) {
    $file = ".deps/$name"
    if (-not (Test-Path -LiteralPath $file)) {
        & curl.exe -fsSL --compressed --proto '=https' --max-time 120 $url -o $file
        if ($LASTEXITCODE) { throw "Could not download $name" }
    }
    if ((Get-FileHash -LiteralPath $file).Hash -ne $hash) { throw "Unexpected $name checksum" }
}
Get-TranslationFile 'bergamot-0.4.9.tgz' 'https://registry.npmjs.org/@browsermt/bergamot-translator/-/bergamot-translator-0.4.9.tgz' '9011BE93222D839D7448FFDF00549D53CE8F541FD782FFC79779D1756397C41F'
Get-TranslationFile 'models.json' 'https://bergamot.s3.amazonaws.com/models/index.json' '759EEAE31DDCF4E1A2EE404E7FD4EBAE6E30BEF89B3CE99C9E3276026B8A09C4'
Get-TranslationFile 'Bergamot-LICENSE.txt' 'https://raw.githubusercontent.com/browsermt/bergamot-translator/main/LICENSE' '1F256ECAD192880510E84AD60474EAB7589218784B9A50BC7CEEE34C2B91F1D5'
New-Item -ItemType Directory -Force dist/Translation | Out-Null
tar.exe -xf .deps/bergamot-0.4.9.tgz --strip-components 1 -C dist/Translation package/worker package/translator.js
if ($LASTEXITCODE) { throw 'Could not extract Bergamot' }
Copy-Item -Path .deps/models.json,.deps/Bergamot-LICENSE.txt,src/translation/* -Destination dist/Translation

function Get-SourceArchive($Name, $Url, $Checksum, [string[]]$Files) {
    $file = ".deps/$Name.tar.gz"
    if (-not (Test-Path $file)) {
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $file
    }
    if ((Get-FileHash $file).Hash -ne $Checksum) { throw "Unexpected $Name checksum" }
    tar.exe -xf $file -C .deps @Files
    if ($LASTEXITCODE) { throw "Could not extract $Name" }
    Copy-Item ".deps/$($Files[0])" "dist/$Name-LICENSE.txt"
}

Get-SourceArchive 'yyjson' 'https://codeload.github.com/ibireme/yyjson/tar.gz/refs/tags/0.13.0' '34E0F62A2BC11AB20D601E8CA1CC2B2079503AA45119A19133D89D19B94A0FAE' @(
    'yyjson-0.13.0/LICENSE','yyjson-0.13.0/src/yyjson.c','yyjson-0.13.0/src/yyjson.h')
Get-SourceArchive 'lz4' 'https://codeload.github.com/lz4/lz4/tar.gz/refs/tags/v1.11.1' '683FED08A844AD012196381E40BADF80C0BBE4962959761416D41C9E67D77EC7' @(
    'lz4-1.11.1/lib/LICENSE','lz4-1.11.1/lib/lz4.c','lz4-1.11.1/lib/lz4.h')

$version = '2026.1214.1444'
if (-not (Test-Path .deps/ubol.zip)) {
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/uBlockOrigin/uBOL-home/releases/download/$version/uBOLite_$version.edge.zip" -OutFile .deps/ubol.zip
}
if ((Get-FileHash .deps/ubol.zip).Hash -ne 'F7A048E07853A3E6604454F90AC7A2C9D81F6141A17795C46B9DF02581A0BD02') {
    throw 'Unexpected uBlock Origin Lite checksum'
}
New-Item -ItemType Directory -Force dist/Extensions/uBOL | Out-Null
tar.exe -xf .deps/ubol.zip -C dist/Extensions/uBOL
if ($LASTEXITCODE) { throw 'Could not extract uBlock Origin Lite' }

if (-not (Test-Path .deps/classic.zip)) {
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/gorhill/uBlock/releases/download/1.77.4/uBlock0_1.77.4.chromium.zip' -OutFile .deps/classic.zip
}
if ((Get-FileHash .deps/classic.zip).Hash -ne 'FE5C6ED9C6EDFAF0DCE1CFF875B2629F647BE40B8AC571C1A5F8FECE8D22E5C4') {
    throw 'Unexpected uBlock Origin checksum'
}
New-Item -ItemType Directory -Force dist/Extensions/uBO | Out-Null
tar.exe -xf .deps/classic.zip -C dist/Extensions/uBO --strip-components 1
if ($LASTEXITCODE -or -not (Test-Path dist/Extensions/uBO/manifest.json)) { throw 'Could not extract uBlock Origin' }

function Get-ExtensionPackage([string]$Name,[string]$Url,[string]$Hash,[bool]$Crx) {
    $package = ".deps/$Name.package"
    if (-not (Test-Path -LiteralPath $package)) {
        & curl.exe --fail --silent --show-error --location --proto '=https' --max-time 120 $Url -o $package
        if ($LASTEXITCODE) { throw "Could not download $Name" }
    }
    if ((Get-FileHash -LiteralPath $package).Hash -ne $Hash) { throw "Unverified $Name release" }
    if ($Crx) {
        $raw = [IO.File]::ReadAllBytes((Resolve-Path $package))
        if ([Text.Encoding]::ASCII.GetString($raw,0,4) -ne 'Cr24' -or [BitConverter]::ToUInt32($raw,4) -ne 3) {
            throw "Unexpected $Name package format"
        }
        $offset = 12 + [BitConverter]::ToUInt32($raw,8)
        $package = ".deps/$Name.zip"
        $stream = [IO.File]::Create("$PSScriptRoot/$package")
        try { $stream.Write($raw,$offset,$raw.Length-$offset) } finally { $stream.Dispose() }
    }
    New-Item -ItemType Directory -Force "dist/Extensions/$Name" | Out-Null
    tar.exe -xf $package -C "dist/Extensions/$Name"
    if ($LASTEXITCODE -or -not (Test-Path "dist/Extensions/$Name/manifest.json")) { throw "Could not extract $Name" }
}

Get-ExtensionPackage 'Bitwarden' 'https://github.com/bitwarden/clients/releases/download/browser-v2026.11.1/bit-dist-chrome-2026.11.1.zip' 'D1E9400834D399B0D00CBA86984F8E43FEEAF008FB8C08FC010F9ED0F9DA51FD' $false
Get-ExtensionPackage 'SecurePass' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dgcmahhkjkpigcpfpmdjnbiakmbdegfeh%26installsource%3Dondemand%26uc' 'A0118380F98B7794F845F888F6A23426B830678F4BE56911D51D2BCB32B5602A' $true

Get-ExtensionPackage 'DarkReader' 'https://github.com/darkreader/darkreader/releases/download/v4.9.137/darkreader-chrome-mv3.zip' '029070F4935DB942E1CCBA2EDE0AE54049918B9A8D70741D192195F0C8FAC65B' $false
Get-ExtensionPackage 'SponsorBlock' 'https://github.com/ajayyy/SponsorBlock/releases/download/6.1.7/ChromeExtension.zip' '7C8E3DC8B5E560B480AE8EFDF28F4F1101FCE0CC32434562A336A89E4962EDA3' $false
Get-ExtensionPackage 'VideoSpeed' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dnffaoalbilbmmfgbnbgppjihopabppdk%26installsource%3Dondemand%26uc' 'E9764B02EA6280123C0EEAB9E027B830F505955EE83DD7886FA06AC9391F0E78' $true
Get-ExtensionPackage 'PrivacyBadger' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dpkehgijcmpdhfbdbbnkijodmdjhbjlgp%26installsource%3Dondemand%26uc' '8B9903BC23C13B7861590116390142A0CD09B2A32FCF7364AB4C9500241669A7' $true

Get-ExtensionPackage 'GoFullPage' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dfdpohaocaechififmbbbbbknoalclacl%26installsource%3Dondemand%26uc' '427EBFB52E130331DBAB922375D3F5765EC33A5D30F1398929E4BDEB0D59A9DC' $true
Get-ExtensionPackage 'DeepL' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dcofdbpoegempjloogbagkncekinflcnj%26installsource%3Dondemand%26uc' '0EB0E0E7D994F064D68782F0A7CEE05AFD907F50E358F268DF540058302A3AD1' $true
Get-ExtensionPackage 'PictureInPicture' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dhkgfoiooedgoejojocmhlaklaeopbecg%26installsource%3Dondemand%26uc' '35A58D7C01FDCF22C856998AE7E71BEF63D4677C2153937009BFBD040E396867' $true
Get-ExtensionPackage 'LanguageTool' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Doldceeleldhonbafppcapldpdifcinji%26installsource%3Dondemand%26uc' 'DBB3CEF4CB9594F54CAA103FB86C5426295C56164081F65CB29864E3CD25A917' $true
Get-ExtensionPackage 'Shazam' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dmmioliijnhnoblpgimnlajmefafdfilb%26installsource%3Dondemand%26uc' 'E6596433DB464E4E70F5F150A11B3A098F3BB6DA550A2DA56E25EA1226F61AC1' $true
Get-ExtensionPackage 'ReturnDislike' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dgebbhagfogifgggkldgodflihgfeippi%26installsource%3Dondemand%26uc' 'ED8A2CE0DFB6188A4066DC907DBAC46F4356130DF4502FC3BBDCC7A965B11383' $true
Get-ExtensionPackage 'Keepa' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dneebplgakaahbhdphmkckjjcegoiijjo%26installsource%3Dondemand%26uc' 'A18FEEB2AF04147063B97AE6AB497D23074E638BF07E9EC3D28C35ECB6B780BE' $true
Get-ExtensionPackage 'SingleFile' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dmpiodijhokgodhhofbcjdecpffjipkle%26installsource%3Dondemand%26uc' 'E5BAFCF80538F1E6934F8F8EE2625E27249E801B012EFD1270A7EC05866095DF' $true
Get-ExtensionPackage 'Consent' 'https://clients2.google.com/service/update2/crx?response=redirect&prodversion=156.0.8078.149&acceptformat=crx3&x=id%3Dmdjildafknihdffpkfmmpnpoiajfjnjd%26installsource%3Dondemand%26uc' 'A9D31D91A90131F7D3CAB2DC3E337E43F75F4F2B68E7FDE812E0CD24A813BE98' $true
Get-ExtensionPackage 'CookieBanners' 'https://github.com/OhMyGuus/I-Still-Dont-Care-About-Cookies/releases/download/v1.1.9/ISDCAC-chrome-source.zip' '8F70AB947CB2D274F4022A970F5DD3CECD8EC02B060E05187BEF9EE3CB18BBCB' $false

function Copy-ExtensionLicense($name, $url, $hash) {
    $file = ".deps/$name.LICENSE.txt"
    if (-not (Test-Path -LiteralPath $file)) {
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $file
    }
    if ((Get-FileHash -LiteralPath $file).Hash -ne $hash) { throw "Unverified license for $name" }
    Copy-Item -LiteralPath $file -Destination "dist/Extensions/$name/LICENSE"
}
Copy-ExtensionLicense 'DarkReader' 'https://raw.githubusercontent.com/darkreader/darkreader/v4.9.137/LICENSE' 'F0A5F835174494F8981B2CBB1A34054D4F887A5C865318650D6A17AFE1C7850E'
Copy-ExtensionLicense 'SponsorBlock' 'https://raw.githubusercontent.com/ajayyy/SponsorBlock/6.1.7/LICENSE' '8CEB4B9EE5ADEDDE47B31E975C1D90C73AD27B6B165A1DCD80C7C545EB65B903'

$worker = "$PSScriptRoot/dist/Extensions/DarkReader/background/index.js"
$source = [IO.File]::ReadAllText($worker)
$signature = 'async function getActiveTab() {'
if (-not $source.Contains($signature)) { throw 'Unexpected Dark Reader worker' }
$bridge = [IO.File]::ReadAllText("$PSScriptRoot/src/dark-reader.js")
$source = $source.Replace($signature, $bridge + "`nasync function getDefaultActiveTab() {")
[IO.File]::WriteAllText($worker, $source, [Text.UTF8Encoding]::new($false))
$worker = "$PSScriptRoot/dist/Extensions/SecurePass/data/js/background-chrome.js"
$source = [IO.File]::ReadAllText($worker)
$signature = 'd.Ay.openBDAuthWindowBg(e.data.url,a)'
if ($source.IndexOf($signature) -lt 0 -or $source.IndexOf($signature) -ne $source.LastIndexOf($signature)) {
    throw 'Unexpected SecurePass window request'
}
$bridge = [IO.File]::ReadAllText("$PSScriptRoot/src/secure-pass.js")
$source = $source.Replace($signature,'brumeOpenLogin(t,e.data.url,a)')
[IO.File]::WriteAllText($worker, $source + [Environment]::NewLine + $bridge, [Text.UTF8Encoding]::new($false))
New-Item -ItemType Directory -Force dist/Extensions/Volume | Out-Null
Copy-Item -Path 'src/volume/*' -Destination 'dist/Extensions/Volume'
Copy-Item -Path 'src/singlefile/brume-save.*' -Destination 'dist/Extensions/SingleFile'
Copy-Item -Path 'src/languagetool/brume-intro.*' -Destination 'dist/Extensions/LanguageTool'

$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$kit = Get-ChildItem "$sdk\Include" -Directory | Where-Object { Test-Path "$($_.FullName)\um\winsqlite\winsqlite3.h" } | Sort-Object Name -Descending | Select-Object -First 1
if (-not $kit) { throw 'Install Windows SDK 10.0.26100.0 or later with WinSQLite' }
$flags = @('-std=c++20','-DUNICODE','-D_UNICODE','-DNOMINMAX','-D_WIN32_WINNT=0x0A00',
           '-Wall','-Wextra','-Wpedantic','-O2','-ffunction-sections','-fdata-sections',
           '-static','-s','-Wl,--gc-sections','-Isrc','-isystem','.deps/build/native/include')
$flags += @('-I.deps','-idirafter',"$($kit.FullName)\um",'-isystem','.deps/yyjson-0.13.0/src','-isystem','.deps/lz4-1.11.1/lib')
$end = (& $Compiler -dumpspecs | Select-String '^\*endfile:' -Context 0,1).Context.PostContext[0]
if ($end -like '*default-manifest.o*') {
    $end = $end.Replace('%{!shared:%:if-exists(default-manifest.o%s)}','')
    Set-Content -Encoding Ascii .deps/app.specs -Value @('*endfile:', $end, '')
    $flags += '-specs=.deps/app.specs'
}
$libs = @("$sdk\Lib\$($kit.Name)\um\x64\winsqlite3.lib","$sdk\Lib\$($kit.Name)\um\x64\ElsCore.lib",'dist/WebView2Loader.dll','-lgdiplus','-lgdi32','-ldwmapi','-lcomctl32','-lole32',
          '-ldwrite','-ld2d1','-lwindowscodecs','-lmfuuid','-lbcrypt','-lcrypt32','-luuid','-lshell32','-lshlwapi','-lnormaliz','-lws2_32','-lpsapi','-lwinhttp')
function Build-Binary([string]$target, [string[]]$sources) {
    & $Compiler @flags @sources @libs -o $target
    if ($LASTEXITCODE) { throw "Failed to build $target" }
}

& "$bin\gcc.exe" -O2 -ffunction-sections -fdata-sections -c .deps/yyjson-0.13.0/src/yyjson.c -DYYJSON_DISABLE_WRITER=1 -DYYJSON_DISABLE_UTILS=1 -DYYJSON_DISABLE_FILE=1 -DYYJSON_READER_DEPTH_LIMIT=128 -o .deps/yyjson.o
if ($LASTEXITCODE) { throw 'yyjson compilation failed' }
& "$bin\gcc.exe" -O2 -ffunction-sections -fdata-sections -c .deps/lz4-1.11.1/lib/lz4.c -o .deps/lz4.o
if ($LASTEXITCODE) { throw 'lz4 compilation failed' }
& "$bin\windres.exe" -c 65001 -I src -I .deps src/brume.rc -O coff -o .deps/brume.res
if ($LASTEXITCODE) { throw 'Resource build failed' }
$core = @('.deps/brume.res','.deps/lz4.o','.deps/yyjson.o')
foreach ($unit in 'profile','processes','browser','panes','drop','translation','pdf','window','paint','landscape','library','import','extensions','hub','flyout','downloads','menu','settings','page_tools','update','media','microphone','player','defaults','suggestions') {
    & $Compiler @flags -c "src/$unit.cpp" -o ".deps/$unit.o"
    if ($LASTEXITCODE) { throw "Failed to compile $unit" }
    $core += ".deps/$unit.o"
}
Build-Binary 'dist/Brume.exe' ($core + @('-mwindows','-municode','src/main.cpp'))
if ($Test) {
    Build-Binary '.deps/update-tests.exe' @('.deps/update.o','.deps/yyjson.o','tests/update.cpp')
    & .\.deps\update-tests.exe
    if ($LASTEXITCODE) { throw 'Update tests failed' }
    Build-Binary '.deps/profile-tests.exe' @('.deps/profile.o','tests/profile.cpp')
    & .\.deps\profile-tests.exe
    if ($LASTEXITCODE) { throw 'Profile tests failed' }
    Copy-Item ".deps/$loader" .deps
    Copy-Item -Recurse -Force dist/PDF,dist/Translation .deps
    Build-Binary '.deps/import-tests.exe' @('.deps/import.o','.deps/profile.o','.deps/lz4.o','.deps/yyjson.o','tests/import.cpp')
    & .\.deps\import-tests.exe
    if ($LASTEXITCODE) { throw 'Import tests failed' }
    Build-Binary '.deps/extensions-tests.exe' @('.deps/extensions.o','tests/extensions.cpp')
    & .\.deps\extensions-tests.exe
    if ($LASTEXITCODE) { throw 'Extension tests failed' }
    if (Get-Command ffmpeg.exe -ErrorAction SilentlyContinue) {
        & ffmpeg.exe -nostdin -loglevel error -y -f lavfi -i 'color=c=red:s=320x180:r=24:d=0.5' -f lavfi -i 'sine=duration=0.5' `
            -vf "drawbox=x=0:y=90:w=320:h=90:color=blue:t=fill,drawbox=x=128:y=0:w=64:h=180:color=white:t=fill:enable='gte(t,0.25)'" `
            -codec:v libx264 -pix_fmt yuv420p -codec:a aac .deps/wallpaper-test.mp4
        if ($LASTEXITCODE) { throw 'Could not create the video wallpaper test clip' }
    }
    Build-Binary '.deps/browser-tests.exe' ($core + @('tests/metrics.cpp','tests/drop.cpp','tests/browser.cpp'))
    & .\.deps\browser-tests.exe
    if ($LASTEXITCODE) { throw 'Browser tests failed' }
}
if ($BenchmarkMsn) {
    Copy-Item ".deps/$loader" .deps
    Build-Binary '.deps/msn-test.exe' ($core + @('tests/metrics.cpp','tests/msn.cpp'))
    $runs = 'default1','low1','gc1','low2','gc2','default2','gc3','default3','low3','pulse1','pulse2','pulse3','eco1','eco2','eco3','combo1','combo2','combo3'
    foreach ($run in $runs) {
        $mode = $run -replace '\d+$',''
        Write-Host "MSN $run"
        & .\.deps\msn-test.exe $mode | Out-File -Encoding utf8 -FilePath ".deps/msn-$run.jsonl"
        if ($LASTEXITCODE) {throw "MSN $run failed"}
    }
}
