# 用正式只读 CLI 按渠道和原提交号查询，先验证文件覆盖再交付事件。
function Read-ChatEvidence([string]$Cli,[string]$ProfilePath,[string]$Source,[string]$Submission) {
    if (Test-Path -LiteralPath (Join-Path $ProfilePath 'trace/events.jsonl')) { throw 'Trace must be disabled' }
    $options = @('--type','chat.main','--field',("content.source="+$Source))
    if ($Submission) { $options += @('--field',("content.submission="+$Submission)) }
    $lines = @(& $Cli --log-query (Join-Path $ProfilePath 'logs') @options | ForEach-Object { $_ | ConvertFrom-Json })
    if ($LASTEXITCODE -ne 0 -or !$lines[-1].ok -or @($lines[-1].files | Where-Object { $_.dropped -or $_.partialTail -or $_.missingSegmentsBefore }).Count) {
        throw 'Software log query did not cover all submitted facts'
    }
    $lines | Where-Object kind -eq record | ForEach-Object { $_.record }
}

# 核对直送只有一次落库，业务线程确实启动了一轮且没有排队。
function Check-ChatAdmission($Facts) {
    $stored = @($Facts | Where-Object event -eq 'input.stored')
    $admitted = @($Facts | Where-Object event -eq 'input.admission')
    if ($stored.Count -ne 1 -or $admitted.Count -ne 1 -or $admitted[0].content.state -ne 'accepted' -or
        !$admitted[0].session -or !$admitted[0].turn -or $stored[0].content.message -ne $admitted[0].content.message) {
        throw 'Missing independent storage and direct admission evidence'
    }
    return $admitted[0]
}
