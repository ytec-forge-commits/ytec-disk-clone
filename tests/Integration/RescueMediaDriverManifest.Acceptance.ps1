param(
    [Parameter(Mandatory)][string]$ManifestPath,
    [Parameter(Mandatory)][AllowEmptyCollection()][string[]]$ExpectedSelectedId,
    [ValidateSet(0,1,2,3)][int]$ExpectedDriverIntent=1
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
# This accepts an actual locally produced media manifest. It never invokes a
# media writer and is not registered in host CTest with a fabricated artifact.
$item=Get-Item -LiteralPath $ManifestPath
if($item.Length -le 0 -or $item.Length -gt 1MB){throw 'Manifest size outside acceptance bound'}
$manifest=[IO.File]::ReadAllText($item.FullName)|ConvertFrom-Json
$recipe=$manifest.nativeWimRecipe
if($recipe.selectedIds -isnot [Array]){
    throw 'nativeWimRecipe.selectedIds must be a JSON array, including zero and one selections'
}
if($recipe.driverIntent -ne $ExpectedDriverIntent -or
   $recipe.completedDrivers -ne $ExpectedSelectedId.Count -or
   $recipe.selectedIds.Count -ne $ExpectedSelectedId.Count){
    throw 'Actual committed driver intent/count differs from the reviewed selection'
}
$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach($id in $recipe.selectedIds){
    if($id -isnot [string] -or $id -cnotmatch '^[a-f0-9]{64}$' -or -not $seen.Add($id)){
        throw 'Actual manifest driver identifiers must be unique content-bound tokens'
    }
}
foreach($id in $ExpectedSelectedId){if(-not $seen.Contains($id)){throw 'A reviewed identifier was omitted or replaced'}}
'PASS: actual media manifest preserves the reviewed driver array and committed count'
