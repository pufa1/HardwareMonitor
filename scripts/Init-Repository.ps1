[CmdletBinding()]
param(
    [string]$RepositoryPath = (Get-Location).Path,
    [string]$Tag = "v1.0.0"
)

$ErrorActionPreference = "Stop"
Set-Location (Resolve-Path $RepositoryPath)

if (-not (Test-Path ".git")) {
    git init
}

@"
# Build output
/build*/
/out/
*.obj
*.pdb
*.ilk
*.ipdb
*.iobj
*.lib
*.exp
*.exe
*.dll
*.zip

# Local runtime state
service.log*
crashdumps/
sessions/
plugins/*.dll

# IDE and local files
.vs/
.idea/
*.user
*.suo
"@ | Set-Content -Encoding ASCII ".gitignore"

git add --all
git diff --cached --quiet
if ($LASTEXITCODE -ne 0) {
    git commit -m "Initialize Hardware Monitor release sources`n`nCo-authored-by: Copilot <223556219+Copilot@users.noreply.github.com>"
    if ($LASTEXITCODE -ne 0) {
        throw "Git commit failed."
    }
}

if (git tag --list $Tag) {
    git tag -d $Tag
}
git tag -a $Tag -m "Hardware Monitor $Tag"
if ($LASTEXITCODE -ne 0) {
    throw "Git tag creation failed."
}
Write-Output "Repository initialized and tagged $Tag"
