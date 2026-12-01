# 本机码流页面：提供静态文件，把上传的码流交给 streameye.exe index，并按偏移读原文件字节。

$ErrorActionPreference = "Stop"
$Port = 8766
$Root = $PSScriptRoot
$PublicRoot = Join-Path $Root "public"
$Exe = Join-Path $Root "streameye.exe"
$OpenDir = Join-Path $env:TEMP "streameye-open"
$script:openPath = $null

function Send-Raw($response, [int]$status, [string]$contentType, [byte[]]$bytes) {
  $response.StatusCode = $status
  $response.ContentType = $contentType
  $response.Headers["Cache-Control"] = "no-store"
  $response.ContentLength64 = $bytes.Length
  if ($bytes.Length -gt 0) {
    $response.OutputStream.Write($bytes, 0, $bytes.Length)
  }
  $response.OutputStream.Close()
}

function Send-Json($response, [int]$status, $payload) {
  $json = $payload | ConvertTo-Json -Compress -Depth 6
  Send-Raw $response $status "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($json))
}

function Send-ErrorMessage($response, [int]$status, [string]$message) {
  Send-Json $response $status @{ error = $message }
}

function Send-File($response, [string]$relativeName) {
  $path = Join-Path $PublicRoot $relativeName
  if (-not (Test-Path -LiteralPath $path)) {
    Send-ErrorMessage $response 404 "未找到"
    return
  }
  $bytes = [System.IO.File]::ReadAllBytes($path)
  $ext = [System.IO.Path]::GetExtension($relativeName).ToLowerInvariant()
  $type = switch ($ext) {
    ".html" { "text/html; charset=utf-8" }
    ".css" { "text/css; charset=utf-8" }
    ".js" { "text/javascript; charset=utf-8" }
    default { "application/octet-stream" }
  }
  Send-Raw $response 200 $type $bytes
}

function Get-UploadExtension($request) {
  $name = [string]$request.QueryString["name"]
  $leaf = [System.IO.Path]::GetFileName($name)
  $ext = [System.IO.Path]::GetExtension($leaf).ToLowerInvariant()
  if ($ext -in @(".mp4", ".m4v", ".264", ".h264")) { return $ext }
  return ".bin"
}

# 保留原扩展名，分析程序才能按 .mp4 走容器解析。
function Save-Upload($request) {
  New-Item -ItemType Directory -Force -Path $OpenDir | Out-Null
  Get-ChildItem -LiteralPath $OpenDir -Force -ErrorAction SilentlyContinue | Remove-Item -Force
  $path = Join-Path $OpenDir ("current" + (Get-UploadExtension $request))
  $body = $request.InputStream
  $output = [System.IO.File]::Create($path)
  try {
    $body.CopyTo($output)
  } finally {
    $output.Close()
    $body.Close()
  }
  return $path
}

function Invoke-Tool([string]$command, [string]$path, [string]$extraArgs) {
  if (-not (Test-Path -LiteralPath $Exe)) {
    return @{ ok = $false; message = "找不到分析程序" }
  }
  $info = New-Object System.Diagnostics.ProcessStartInfo
  $info.FileName = $Exe
  $info.Arguments = $command + ' "' + $path.Replace('"', '') + '"' + $extraArgs
  $info.UseShellExecute = $false
  $info.CreateNoWindow = $true
  $info.RedirectStandardOutput = $true
  $info.RedirectStandardError = $true
  $info.EnvironmentVariables["STREAMEYE_UTF8"] = "1"
  $utf8 = New-Object System.Text.UTF8Encoding $false
  $info.StandardOutputEncoding = $utf8
  $info.StandardErrorEncoding = $utf8
  $process = New-Object System.Diagnostics.Process
  $process.StartInfo = $info
  [void]$process.Start()
  $stdoutTask = $process.StandardOutput.ReadToEndAsync()
  $stderrTask = $process.StandardError.ReadToEndAsync()
  $process.WaitForExit()
  $stdout = $stdoutTask.Result.Trim()
  $stderr = $stderrTask.Result.Trim()
  if ($process.ExitCode -ne 0) {
    if ([string]::IsNullOrWhiteSpace($stderr)) { $stderr = "无法分析这个文件" }
    return @{ ok = $false; message = $stderr }
  }
  return @{ ok = $true; json = $stdout }
}

function Invoke-Index([string]$path, [string]$extraArgs) {
  return Invoke-Tool "index" $path $extraArgs
}

function Invoke-Picture([string]$path, [string]$extraArgs) {
  if (-not (Test-Path -LiteralPath $Exe)) {
    return @{ ok = $false; message = "找不到分析程序" }
  }
  $info = New-Object System.Diagnostics.ProcessStartInfo
  $info.FileName = $Exe
  $info.Arguments = 'picture "' + $path.Replace('"', '') + '"' + $extraArgs
  $info.UseShellExecute = $false
  $info.CreateNoWindow = $true
  $info.RedirectStandardOutput = $true
  $info.RedirectStandardError = $true
  $info.EnvironmentVariables["STREAMEYE_UTF8"] = "1"
  $utf8 = New-Object System.Text.UTF8Encoding $false
  $info.StandardErrorEncoding = $utf8
  $process = New-Object System.Diagnostics.Process
  $process.StartInfo = $info
  [void]$process.Start()
  $memory = New-Object System.IO.MemoryStream
  $stdoutTask = $process.StandardOutput.BaseStream.CopyToAsync($memory)
  $stderrTask = $process.StandardError.ReadToEndAsync()
  $process.WaitForExit()
  $stdoutTask.Wait()
  $stderr = $stderrTask.Result.Trim()
  if ($process.ExitCode -ne 0) {
    if ([string]::IsNullOrWhiteSpace($stderr)) { $stderr = "无法分析这个文件" }
    return @{ ok = $false; message = $stderr }
  }
  return @{ ok = $true; bytes = $memory.ToArray() }
}

function Handle-Open($request, $response) {
  $path = Save-Upload $request
  $result = Invoke-Index $path ""
  if (-not $result.ok) {
    $script:openPath = $null
    Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    Send-ErrorMessage $response 400 $result.message
    return
  }
  $script:openPath = $path
  Send-Raw $response 200 "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($result.json))
}

function Handle-Bytes($request, $response) {
  if ([string]::IsNullOrEmpty($script:openPath) -or -not (Test-Path -LiteralPath $script:openPath)) {
    Send-ErrorMessage $response 400 "请先打开文件"
    return
  }
  $offsetText = [string]$request.QueryString["offset"]
  $lengthText = [string]$request.QueryString["length"]
  $offset = 0L
  $length = 0L
  $offsetOk = [long]::TryParse($offsetText, [ref]$offset)
  $lengthOk = [long]::TryParse($lengthText, [ref]$length)
  $fileLength = (Get-Item -LiteralPath $script:openPath).Length
  if (-not $offsetOk -or -not $lengthOk -or $offset -lt 0 -or $length -lt 0 -or $length -gt 1048576 -or ($offset + $length) -gt $fileLength) {
    Send-ErrorMessage $response 400 "无法读取这段字节"
    return
  }
  $stream = [System.IO.File]::Open($script:openPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)
  try {
    [void]$stream.Seek($offset, [System.IO.SeekOrigin]::Begin)
    $bytes = New-Object byte[] ([int]$length)
    $read = 0
    while ($read -lt $bytes.Length) {
      $count = $stream.Read($bytes, $read, $bytes.Length - $read)
      if ($count -le 0) { break }
      $read += $count
    }
    if ($read -ne $bytes.Length) {
      Send-ErrorMessage $response 400 "无法读取这段字节"
      return
    }
  } finally {
    $stream.Close()
  }
  Send-Raw $response 200 "application/octet-stream" $bytes
}

function Handle-Span($request, $response) {
  if ([string]::IsNullOrEmpty($script:openPath) -or -not (Test-Path -LiteralPath $script:openPath)) {
    Send-ErrorMessage $response 400 "请先打开文件"
    return
  }
  $fromText = [string]$request.QueryString["from"]
  $countText = [string]$request.QueryString["count"]
  $from = 0L
  $count = 0L
  $fromOk = [long]::TryParse($fromText, [ref]$from)
  $countOk = [long]::TryParse($countText, [ref]$count)
  $fileLength = (Get-Item -LiteralPath $script:openPath).Length
  if (-not $fromOk -or -not $countOk -or $from -lt 0 -or $count -lt 0 -or ($from + $count) -gt $fileLength) {
    Send-ErrorMessage $response 400 "码流提前结束"
    return
  }
  $ext = [System.IO.Path]::GetExtension($script:openPath).ToLowerInvariant()
  if (($ext -eq ".mp4" -or $ext -eq ".m4v") -and -not ($from -eq 0 -and $count -eq $fileLength)) {
    Send-ErrorMessage $response 400 "MP4 请按帧范围分析"
    return
  }
  $result = Invoke-Index $script:openPath (" " + $from + " " + $count)
  if (-not $result.ok) {
    Send-ErrorMessage $response 400 $result.message
    return
  }
  Send-Raw $response 200 "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($result.json))
}

function Handle-Frame($request, $response) {
  if ([string]::IsNullOrEmpty($script:openPath) -or -not (Test-Path -LiteralPath $script:openPath)) {
    Send-ErrorMessage $response 400 "请先打开文件"
    return
  }
  $indexText = [string]$request.QueryString["index"]
  $index = 0L
  if (-not [long]::TryParse($indexText, [ref]$index) -or $index -lt 0) {
    Send-ErrorMessage $response 400 "没有这一帧"
    return
  }
  $view = [string]$request.QueryString["view"]
  $picture = $view -ne ""
  if ($picture -and $view -ne "decoded" -and $view -ne "predicted" -and $view -ne "unfiltered" -and $view -ne "residual") {
    Send-ErrorMessage $response 400 "没有这一帧"
    return
  }
  $fromText = [string]$request.QueryString["from"]
  $countText = [string]$request.QueryString["count"]
  $extra = " " + $index
  if ($picture) { $extra += " " + $view }
  if ($fromText -ne "" -or $countText -ne "") {
    $from = 0L
    $count = 0L
    $fromOk = [long]::TryParse($fromText, [ref]$from)
    $countOk = [long]::TryParse($countText, [ref]$count)
    $fileLength = (Get-Item -LiteralPath $script:openPath).Length
    if (-not $fromOk -or -not $countOk -or $from -lt 0 -or $count -lt 0 -or ($from + $count) -gt $fileLength) {
      Send-ErrorMessage $response 400 "码流提前结束"
      return
    }
    $ext = [System.IO.Path]::GetExtension($script:openPath).ToLowerInvariant()
    if (($ext -eq ".mp4" -or $ext -eq ".m4v") -and -not ($from -eq 0 -and $count -eq $fileLength)) {
      Send-ErrorMessage $response 400 "MP4 请按帧范围分析"
      return
    }
    if ($picture) {
      $extra = " " + $index + " " + $view + " " + $from + " " + $count
    } else {
      $extra = " " + $index + " " + $from + " " + $count
    }
  }
  if ($picture) {
    $result = Invoke-Picture $script:openPath $extra
    if (-not $result.ok) {
      Send-ErrorMessage $response 400 $result.message
      return
    }
    $bytes = $result.bytes
    if ($null -eq $bytes -or $bytes.Length -lt 12) {
      Send-ErrorMessage $response 400 "无法分析这个文件"
      return
    }
    $width = [BitConverter]::ToUInt32($bytes, 0)
    $height = [BitConverter]::ToUInt32($bytes, 4)
    $full = [BitConverter]::ToUInt32($bytes, 8)
    $need = [int64]$width * [int64]$height * 3 / 2
    if ($width -le 0 -or $height -le 0 -or $need -le 0 -or $need -gt 200000000 -or $bytes.Length -ne (12 + $need)) {
      Send-ErrorMessage $response 400 "无法分析这个文件"
      return
    }
    $body = New-Object byte[] ([int]$need)
    [Buffer]::BlockCopy($bytes, 12, $body, 0, [int]$need)
    $response.Headers["X-Width"] = [string]$width
    $response.Headers["X-Height"] = [string]$height
    $response.Headers["X-Full-Range"] = $(if ($full -ne 0) { "1" } else { "0" })
    Send-Raw $response 200 "application/octet-stream" $body
    return
  }
  $result = Invoke-Tool "macroblocks" $script:openPath $extra
  if (-not $result.ok) {
    Send-ErrorMessage $response 400 $result.message
    return
  }
  Send-Raw $response 200 "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($result.json))
}

$listener = New-Object System.Net.HttpListener
$listener.Prefixes.Add("http://127.0.0.1:$Port/")
$listener.Start()
Write-Host "码流页面: http://127.0.0.1:$Port/"

try {
  while ($listener.IsListening) {
    $context = $listener.GetContext()
    $request = $context.Request
    $response = $context.Response
    $path = $request.Url.AbsolutePath
    $method = $request.HttpMethod
    try {
      if ($path -eq "/favicon.ico") {
        $response.StatusCode = 204
        $response.OutputStream.Close()
      } elseif ($method -eq "GET" -and ($path -eq "/" -or $path -eq "/index.html")) {
        Send-File $response "index.html"
      } elseif ($method -eq "GET" -and $path -eq "/styles.css") {
        Send-File $response "styles.css"
      } elseif ($method -eq "GET" -and $path -eq "/app.js") {
        Send-File $response "app.js"
      } elseif ($method -eq "POST" -and $path -eq "/api/open") {
        Handle-Open $request $response
      } elseif ($method -eq "GET" -and $path -eq "/api/bytes") {
        Handle-Bytes $request $response
      } elseif ($method -eq "GET" -and $path -eq "/api/index") {
        Handle-Span $request $response
      } elseif ($method -eq "GET" -and $path -eq "/api/frame") {
        Handle-Frame $request $response
      } else {
        Send-ErrorMessage $response 404 "未找到"
      }
      Write-Host ("{0} {1}" -f $method, $path)
    } catch {
      Write-Host ("ERROR {0} {1}: {2}" -f $method, $path, $_.Exception.Message)
      try {
        if ($response.OutputStream.CanWrite) {
          Send-ErrorMessage $response 500 "服务器暂时无法处理请求"
        }
      } catch {}
    }
  }
} finally {
  $listener.Stop()
  $listener.Close()
}
