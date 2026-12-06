param(
    [string]$OutDir,
    [string]$Backdrop = '',
    [string[]]$Pages = @('0:0'),
    [int]$WaitMs = 3500,
    [switch]$Insert,
    [string]$Clicks = '',
    [string]$Tag = ''
)
$ErrorActionPreference = 'Stop'
$exe = 'C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\bin\AmphsPreview.exe'
New-Item -ItemType Directory -Force $OutDir | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class U32 {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
}
'@
$Pages = ($Pages -join ',') -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ }
foreach ($p in $Pages) {
    $env:AMPHS_PREVIEW_TAB = $p
    $env:AMPHS_PREVIEW_SHOT = $OutDir
    if ($Backdrop) { $env:AMPHS_PREVIEW_BACKDROP = $Backdrop }
    $proc = Start-Process $exe -PassThru
    Start-Sleep -Milliseconds $WaitMs
    $proc.Refresh()
    if ($Insert) {
        [void][U32]::PostMessage($proc.MainWindowHandle, 0x0100, [IntPtr]0x2D, [IntPtr]0)
        Start-Sleep -Milliseconds 900
    }
    if ($Clicks) {
        foreach ($c in ($Clicks -split ';')) {
            $xy = $c -split ','
            $x = [int]$xy[0]; $y = [int]$xy[1]
            $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
            $h = $proc.MainWindowHandle
            [void][U32]::PostMessage($h, 0x0200, [IntPtr]0, $lp)
            Start-Sleep -Milliseconds 120
            if ($xy.Count -ge 3 -and $xy[2] -eq 'r') {
                [void][U32]::PostMessage($h, 0x0204, [IntPtr]2, $lp)
                Start-Sleep -Milliseconds 60
                [void][U32]::PostMessage($h, 0x0205, [IntPtr]0, $lp)
            } elseif ($xy.Count -ge 3 -and $xy[2] -eq 'h') {
            } else {
                [void][U32]::PostMessage($h, 0x0201, [IntPtr]1, $lp)
                Start-Sleep -Milliseconds 60
                [void][U32]::PostMessage($h, 0x0202, [IntPtr]0, $lp)
            }
            Start-Sleep -Milliseconds 700
        }
    }
    $bmp = Join-Path $OutDir 'shot.bmp'
    if (Test-Path $bmp) { Remove-Item $bmp -Force }
    $req = Join-Path $OutDir 'shot.req'
    Set-Content -Path $req -Value 'x' -Encoding ascii
    $t = 0
    while ((Test-Path $req) -and $t -lt 40) { Start-Sleep -Milliseconds 100; $t++ }
    Start-Sleep -Milliseconds 200
    $name = 'page_' + ($p -replace ':', '_') + $Tag + '.png'
    if (Test-Path $bmp) {
        $img = [System.Drawing.Image]::FromFile($bmp)
        $img.Save((Join-Path $OutDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
        $img.Dispose()
        Write-Output "ok $name"
    } else {
        Write-Output "FAIL $p"
    }
    try { Stop-Process -Id $proc.Id -Force -Confirm:$false -ErrorAction Stop } catch {}
    Start-Sleep -Milliseconds 300
}
