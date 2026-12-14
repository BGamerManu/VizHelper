# Downloads the libraries the C++ build needs into cpp/deps and checks each against its SHA-256.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$deps = Join-Path $PSScriptRoot 'deps'
New-Item -ItemType Directory -Force (Join-Path $deps 'archives') | Out-Null

$libs = @(
    @{ file = 'SDL2-devel-2.32.10-mingw.tar.gz'; dir = 'SDL2-2.32.10'; sha = '83A5D74012311EDC3C0D40EA6FAECBE57AD692AA033FA5DC273CC937E3938FF2'
       url = 'https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.tar.gz' },
    @{ file = 'SDL2_ttf-devel-2.24.0-mingw.tar.gz'; dir = 'SDL2_ttf-2.24.0'; sha = '3A09E0A967AD53ECA3FF2701DE4D0DF3369C0368739A1088A78D9D74908EF2C3'
       url = 'https://github.com/libsdl-org/SDL_ttf/releases/download/release-2.24.0/SDL2_ttf-devel-2.24.0-mingw.tar.gz' },
    @{ file = 'SDL2_image-devel-2.8.8-mingw.tar.gz'; dir = 'SDL2_image-2.8.8'; sha = '67446B12F14E4667B76A5721C91E419363E65B74B66CDE8057EDB29ADD90CD42'
       url = 'https://github.com/libsdl-org/SDL_image/releases/download/release-2.8.8/SDL2_image-devel-2.8.8-mingw.tar.gz' },
    @{ file = 'SDL2_mixer-devel-2.8.1-mingw.tar.gz'; dir = 'SDL2_mixer-2.8.1'; sha = 'B6C98EECD308AA9922EDE0AAC466BB5DEA6C3E9B9B59DD496009F778C90D83D7'
       url = 'https://github.com/libsdl-org/SDL_mixer/releases/download/release-2.8.1/SDL2_mixer-devel-2.8.1-mingw.tar.gz' },
    @{ file = 'enet-1.3.18.tar.gz'; dir = 'enet-1.3.18'; sha = '28603C895F9ED24A846478180EE72C7376B39B4BB1287B73877E5EAE7D96B0DD'
       url = 'https://github.com/lsalzman/enet/archive/refs/tags/v1.3.18.tar.gz' },
    @{ file = 'libogg-1.3.6.tar.gz'; dir = 'libogg-1.3.6'; sha = '83E6704730683D004D20E21B8F7F55DCB3383CDF84C0DAEDF30BDE175F774638'
       url = 'https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.gz' },
    @{ file = 'libtheora-1.1.1.tar.gz'; dir = 'libtheora-1.1.1'; sha = '40952956C47811928D1E7922CDA3BC1F427EB75680C3C37249C91E949054916B'
       url = 'https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.gz' },
    @{ file = 'imgui-1.91.9b.tar.gz'; dir = 'imgui-1.91.9b'; sha = '8E1BBC76C71D74FEF2FB85DB7E7CA8EBA13D6A86623C54992B60162DB554FFDB'
       url = 'https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9b.tar.gz' }
)

foreach ($lib in $libs) {
    $archive = Join-Path $deps "archives/$($lib.file)"
    if (-not (Test-Path $archive)) {
        Write-Host "Downloading $($lib.file)"
        Invoke-WebRequest -Uri $lib.url -OutFile $archive
    }
    if ((Get-FileHash $archive -Algorithm SHA256).Hash -ne $lib.sha) { throw "Wrong SHA-256: delete $archive and run again" }
    if (-not (Test-Path (Join-Path $deps $lib.dir))) {
        & "$env:SystemRoot\System32\tar.exe" -xf $archive -C $deps
        if ($LASTEXITCODE) { throw "Could not extract $archive" }
    }
}

# Dear ImGui is patched to behave like the older version the Lua VizHelper ships with (imgui-beebviz.patch)
$dir = Join-Path $deps 'imgui-1.91.9b'
$patched = '1AC63CA7357572A55516D99B497C10EBFF606B93E3364E10171D7FA5FCCB0DCA'
if ((Get-FileHash (Join-Path $dir 'imgui_widgets.cpp') -Algorithm SHA256).Hash -ne $patched) {
    $env:GIT_CEILING_DIRECTORIES = $deps  # patch the plain folder, not the repository around it
    Push-Location $dir
    try { git -c core.autocrlf=false apply (Join-Path $PSScriptRoot 'imgui-beebviz.patch') } finally { Pop-Location }
    if ((Get-FileHash (Join-Path $dir 'imgui_widgets.cpp') -Algorithm SHA256).Hash -ne $patched) { throw 'The ImGui patch did not apply' }
}
