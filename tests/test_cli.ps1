$ErrorActionPreference = "Stop"

$exe = (Resolve-Path ".\minigit.exe").Path
$repo = Join-Path $PSScriptRoot "tmp_cli_repo"
if (Test-Path $repo) { Remove-Item -Recurse -Force $repo }
New-Item -ItemType Directory -Path $repo | Out-Null

function Run-MG {
    param([string[]]$ArgsList)
    $out = & $exe --repo $repo @ArgsList 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "minigit failed ($LASTEXITCODE): $out"
    }
    return ($out -join "`n")
}

function Run-MG-Json {
    param([string[]]$ArgsList)
    $raw = Run-MG ($ArgsList + "--json")
    $parsed = $raw | ConvertFrom-Json
    if (-not $parsed.command_result.ok) {
        throw "command_result.ok was false: $($parsed.command_result.message)"
    }
    return $parsed
}

# 1. init
$j = Run-MG-Json @("init", $repo)
if (-not $j.repo_initialized) { throw "Expected repo_initialized=true" }
if ($j.head.ref -ne "refs/heads/main") { throw "Expected HEAD ref refs/heads/main" }

# 2. add + commit
Set-Content -Path (Join-Path $repo "readme.txt") -Value "v1" -NoNewline
Set-Content -Path (Join-Path $repo "shared.txt") -Value "same" -NoNewline
$null = Run-MG-Json @("add", ".")
$j = Run-MG-Json @("commit", "-m", "init commit", "--author", "Dev1")
$c1 = $j.head.commit
if ($j.commits.Count -ne 1) { throw "Expected 1 commit" }
if ($j.blobs.Count -ne 2) { throw "Expected 2 blobs" }

# 3. deduplication test: identical content in another file should NOT add a new blob
Set-Content -Path (Join-Path $repo "shared_copy.txt") -Value "same" -NoNewline
$null = Run-MG-Json @("add", "shared_copy.txt")
$j = Run-MG-Json @("commit", "-m", "add duplicate content")
if ($j.blobs.Count -ne 2) { throw "Expected deduplicated blob count to remain 2, got $($j.blobs.Count)" }

# 4. branch + diverge + 3-way merge
$null = Run-MG-Json @("branch", "feat")
$null = Run-MG-Json @("checkout", "feat")
Set-Content -Path (Join-Path $repo "feat.txt") -Value "feat-only" -NoNewline
$null = Run-MG-Json @("add", ".")
$j = Run-MG-Json @("commit", "-m", "feat commit")

$null = Run-MG-Json @("checkout", "main")
Set-Content -Path (Join-Path $repo "main.txt") -Value "main-only" -NoNewline
$null = Run-MG-Json @("add", ".")
$null = Run-MG-Json @("commit", "-m", "main commit")

$j = Run-MG-Json @("merge", "feat", "--author", "Dev1")
$mergeCommit = $j.commits | Where-Object { $_.hash -eq $j.head.commit }
if ($mergeCommit.parents.Count -ne 2) { throw "Expected 2 parents on merge commit" }

# 5. detached HEAD via short hash prefix
$shortC1 = $c1.Substring(0, 8)
$j = Run-MG-Json @("checkout", $shortC1)
if (-not $j.head.detached) { throw "Expected detached HEAD" }
if ($j.head.commit -ne $c1) { throw "Expected HEAD at $c1" }

# 6. conflict test
$null = Run-MG-Json @("checkout", "main")
$null = Run-MG-Json @("branch", "conflict_br")
Set-Content -Path (Join-Path $repo "readme.txt") -Value "main-edit" -NoNewline
$null = Run-MG-Json @("add", "readme.txt")
$null = Run-MG-Json @("commit", "-m", "main conflict side")

$null = Run-MG-Json @("checkout", "conflict_br")
Set-Content -Path (Join-Path $repo "readme.txt") -Value "br-edit" -NoNewline
$null = Run-MG-Json @("add", "readme.txt")
$null = Run-MG-Json @("commit", "-m", "br conflict side")

$null = Run-MG-Json @("checkout", "main")
$conflictRaw = & $exe --repo $repo merge conflict_br --json
if ($LASTEXITCODE -eq 0) { throw "Expected non-zero exit code on merge conflict" }
$cj = ($conflictRaw -join "`n") | ConvertFrom-Json
if ($cj.command_result.conflicts -notcontains "readme.txt") {
    throw "Expected readme.txt in conflicts"
}
$content = Get-Content (Join-Path $repo "readme.txt") -Raw
if ($content -notmatch "<<<<<<< HEAD") { throw "Expected conflict markers in readme.txt" }

Remove-Item -Recurse -Force $repo
Write-Host "[PASS] All CLI & JSON integration tests passed!"
