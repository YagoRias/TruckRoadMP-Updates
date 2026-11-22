param(
    [string]$Version = "v0.3.15",
    [string[]]$AssetPaths = @(
        "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.15.zip",
        "D:\TruckRoadMP\target\TruckRoadMP-Patch-v0.3.15.zip"
    ),
    [string]$NotesPath = "D:\TruckRoadMP\target\v0315_release_notes.md",
    [string[]]$Repos = @("YagoRias/TruckRoadMP", "YagoRias/TruckRoadMP-Updates")
)

$ErrorActionPreference = 'Stop'

# ── Pull the PAT from Git Credential Manager (never printed) ────────────────
$inFile = Join-Path $env:TEMP 'trmp_rel_cred_in.txt'
$outFile = Join-Path $env:TEMP 'trmp_rel_cred_out.txt'
[IO.File]::WriteAllText($inFile, "protocol=https`nhost=github.com`n`n")
Start-Process -FilePath 'git' -ArgumentList @('credential','fill') -RedirectStandardInput $inFile `
    -RedirectStandardOutput $outFile -NoNewWindow -Wait | Out-Null
$credTxt = [IO.File]::ReadAllText($outFile)
Remove-Item $inFile, $outFile -Force -ErrorAction SilentlyContinue
$token = (($credTxt -split "`n" | Where-Object { $_ -like 'password=*' }) -replace '^password=', '').Trim()
if (-not $token) { throw "GitHub token could not be obtained from Git Credential Manager." }

$headers = @{
    'User-Agent'         = 'trmp-release'
    'Authorization'      = "Bearer $token"
    'Accept'             = 'application/vnd.github+json'
    'X-GitHub-Api-Version' = '2022-11-28'
}

$notes = if (Test-Path $NotesPath) { [IO.File]::ReadAllText($NotesPath) } else { "TruckRoadMP $Version" }

foreach ($assetPath in $AssetPaths) {
    if (-not (Test-Path $assetPath)) { throw "Asset missing: $assetPath" }
}

foreach ($repo in $Repos) {
    Write-Host "=== Publishing $Version to $repo ===" -ForegroundColor Cyan

    # Existing release with the same tag? (409 conflict otherwise)
    $existing = $null
    try {
        $existing = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/tags/$Version" -Headers $headers -TimeoutSec 30
    } catch { $existing = $null }

    if ($existing) {
        Write-Host "  Release $Version already exists (id $($existing.id)) - updating body & assets in place." -ForegroundColor Yellow
        $releaseId = $existing.id
        $patchBody = @{ body = $notes; name = "TruckRoadMP $Version" } | ConvertTo-Json -Depth 5
        $patchBytes = [System.Text.Encoding]::UTF8.GetBytes($patchBody)
        Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/$releaseId" -Headers $headers -Method Patch -Body $patchBytes -ContentType 'application/json; charset=utf-8' -TimeoutSec 60 | Out-Null
        Write-Host "  Release body updated." -ForegroundColor Green
        foreach ($assetPath in $AssetPaths) {
            $fileName = Split-Path $assetPath -Leaf
            $already = $existing.assets | Where-Object { $_.name -eq $fileName } | Select-Object -First 1
            if ($already) {
                Write-Host "  Deleting stale asset $fileName (id $($already.id))" -ForegroundColor Yellow
                Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/assets/$($already.id)" -Headers $headers -Method Delete -TimeoutSec 60 | Out-Null
            }
        }
    } else {
        # The release must point at a commit that actually carries the tag, so
        # resolve the repository's default branch (master for the main repo,
        # main for the updates mirror) instead of hard-coding one.
        $defaultBranch = "master"
        try {
            $repoInfo = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo" -Headers $headers -TimeoutSec 30
            if ($repoInfo.default_branch) { $defaultBranch = $repoInfo.default_branch }
        } catch { }
        $body = @{
            tag_name         = $Version
            target_commitish = $defaultBranch
            name             = "TruckRoadMP $Version"
            body             = $notes
            draft            = $false
            prerelease       = $false
        } | ConvertTo-Json -Depth 5
        # PowerShell 5.1 sends a string body in the default ANSI code page, which
        # corrupts the UTF-8 Turkish characters in the notes and makes GitHub
        # answer "Problems parsing JSON". Send explicit UTF-8 bytes instead.
        $bodyBytes = [System.Text.Encoding]::UTF8.GetBytes($body)
        $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases" -Headers $headers -Method Post -Body $bodyBytes -ContentType 'application/json; charset=utf-8' -TimeoutSec 60
        $releaseId = $rel.id
        Write-Host "  Created release id=$releaseId url=$($rel.html_url)" -ForegroundColor Green
    }

    foreach ($assetPath in $AssetPaths) {
        $fileName = Split-Path $assetPath -Leaf
        $sizeMb = [math]::Round((Get-Item $assetPath).Length / 1MB, 2)
        Write-Host "  Uploading $fileName ($sizeMb MB)..." -ForegroundColor Yellow
        $bytes = [IO.File]::ReadAllBytes($assetPath)
        $uploadHeaders = @{
            'User-Agent'    = 'trmp-release'
            'Authorization' = "Bearer $token"
            'Accept'        = 'application/vnd.github+json'
            'Content-Type'  = 'application/octet-stream'
        }
        $uri = "https://uploads.github.com/repos/$repo/releases/$releaseId/assets?name=$([uri]::EscapeDataString($fileName))"
        Invoke-RestMethod -Uri $uri -Headers $uploadHeaders -Method Post -Body $bytes -TimeoutSec 600 | Out-Null
        Write-Host "  [OK] uploaded $fileName" -ForegroundColor Green
    }

    # Verify
    $final = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/tags/$Version" -Headers $headers -TimeoutSec 30
    Write-Host ("  VERIFY: tag={0} assets={1} url={2}" -f $final.tag_name, $final.assets.Count, $final.html_url) -ForegroundColor Green
    foreach ($a in $final.assets) {
        Write-Host ("    - {0} ({1} bytes)" -f $a.name, $a.size)
    }
}

Write-Host "=== RELEASE PUBLISH COMPLETE ($Version) ===" -ForegroundColor Green
