//%attributes = {"invisible":true}
var $ignored : Integer
var $parameter; $name; $target; $job : Text
var $request; $result; $report; $options : Object
var $fixtures; $scratch : 4D.Folder
var $page; $pdf; $file : 4D.File
var $stream : 4D.FileHandle
var $failing; $slow : cs.Surya.Surya
var $codec : cs.Surya._SuryaCodec
var $cli : cs.Surya._CLI
var $format : Text
var $blob : Blob
var $tool : cs.Surya.Surya
var $requestFile; $statusFile : 4D.File
var $renamedExecutable : 4D.File
var $invalid : Variant
var HOST_StatusFile : 4D.File
var HOST_Phase : Text
var HOST_Timing : Collection
var HOST_PreviousHandler : Text
$ignored:=Get database parameter(User param value; $parameter)
If (Is Windows)
	$requestFile:=File($parameter; fk platform path)
Else
	$requestFile:=File($parameter; fk posix path)
End if
$request:=JSON Parse($requestFile.getText())
If (Is Windows)
	$statusFile:=File($request.status; fk platform path)
Else
	$statusFile:=File($request.status; fk posix path)
End if
$statusFile.setText("{\"success\":false,\"phase\":\"starting\"}")
HOST_StatusFile:=$statusFile
Host_step("constructor")
HOST_PreviousHandler:=Method called on error(ek local)
ON ERR CALL("Host_error"; ek local)
$target:="macOS-universal"
If (Is Windows)
	$target:="Windows-x64"
End if
$fixtures:=Folder(Folder("/RESOURCES/fixtures").platformPath; fk platform path)
$page:=$fixtures.file("page.png")
$pdf:=$fixtures.file("two pages 日本語.pdf")
$scratch:=$statusFile.parent.folder("scratch 日本語")
$scratch.create()
Use (Storage)
	Storage.hostAsync:=New shared object("counts"; New shared object; "results"; New shared object)
End use
$cli:=cs.Surya._CLI.new("surya-cli"; $target)
$codec:=cs.Surya._SuryaCodec.new()
// H01: the constructor starts nothing and reports unknown options from every call.
$options:=New object("backend"; "fake"; "fixture"; $fixtures.file("page.json").path)
If (Is Windows)
	$options.fixture:=$fixtures.file("page.json").platformPath
End if
$tool:=cs.Surya.Surya.new($options)
$report:=New object("success"; True; "finished"; False; "cases"; New collection)
$report.compiled:=$cli.compiled
$report.constructor:=New object("dpi"; $tool.settings.dpi; "model"; $tool.settings.model; "server"; cs.Surya._SuryaServer.new().state.state)
$report.unknownOption:=cs.Surya.Surya.new(New object("bogus"; 1)).ocrFile($page)
$report.wrongOption:=cs.Surya.Surya.new(New object("dpi"; "high")).capabilities()
$options:=OB Copy($options)
$options.fixture:=Replace string($options.fixture; "page.json"; "slow.json")
$slow:=cs.Surya.Surya.new($options)
$options.fixture:=Replace string($options.fixture; "slow.json"; "failing.json")
$failing:=cs.Surya.Surya.new($options)
If ($request.expectCompiled#$report.compiled)
	$report.success:=False
End if
Host_step("renamed executable")
If (Is Windows)
	$renamedExecutable:=File($request.executable; fk platform path)
Else
	$renamedExecutable:=File($request.executable; fk posix path)
End if
$report.renamedExecutable:=cs.Surya._Process.new().execute($renamedExecutable; New collection("--version"))
If (Not($report.renamedExecutable.ok))
	$report.success:=False
End if
// H02: every case pairs the raw process result with the value of the API.
Host_step("version")
$result:=$cli.execute(New collection("--version"))
$report.version:=$tool.version()
If (Not($report.version.ok))
	$report.success:=False
Else
	$result.value:=$report.version.value
	If ($report.version.value.version#"21.0.0")
		$report.success:=False
	End if
End if
$report.cases.push($result)
Host_step("file OCR in every text format")
For each ($format; New collection("text"; "markdown"; "html"))
	$result:=$cli.execute(New collection("--input"; $page; "--format"; $format; "--backend"; "fake"; "--fixture"; $fixtures.file("page.json")))
	$result.value:=New object("content"; $tool.ocrFile($page; New object("format"; $format)).value.content)
	$report.cases.push($result)
End for each
Host_step("capabilities and models")
$report.capabilities:=$tool.capabilities()
$report.models:=$tool.models()
$report.verifyMissing:=cs.Surya.Surya.new(New object("modelsPath"; $scratch.path)).verifyModel()
$report.missingModel:=cs.Surya.Surya.new(New object("modelsPath"; $scratch.path)).ocrFile($page)
$report.fetchLicense:=cs.Surya.Surya.new(New object("modelsPath"; $scratch.path)).fetchModel()
Host_step("documents")
$report.file:=$tool.ocrFile($page)
$blob:=$page.getContent()
$report.blob:=$tool.ocrBlob($blob; "page.png")
$report.blob4D:=$tool.ocrBlob($page.getContent(); "請求書.png"; New object("format"; "text"))
$stream:=$page.open("read")
$report.stream:=$tool.ocrStream($stream; "page.png"; New object("format"; "text"))
$stream:=Null
$report.pdf:=$tool.ocrFile($pdf)
$report.pdfPage:=$tool.convertFile($pdf; New object("pages"; "2"))
$report.layout:=$tool.layoutFile($page)
$report.block:=$tool.blockFile($page; New object("region"; New collection(58; 197; 651; 378)))
Host_step("output files")
$report.output:=New collection
$options:=New object("format"; "markdown"; "outputFile"; $scratch.file("結果 page.md"))
$report.output.push($tool.ocrFile($page; $options))
$report.output.push($tool.ocrFile($page; $options))
$options.overwrite:=True
$report.output.push($tool.ocrFile($page; $options))
$report.outputText:=$scratch.file("結果 page.md").getText("UTF-8"; Document with LF)
Host_step("errors")
$report.missingFile:=$tool.ocrFile($fixtures.file("missing 日本語.png"))
$report.unsupportedInput:=$tool.ocrFile($fixtures.file("page.json"))
$report.badOption:=$tool.ocrFile($page; New object("speed"; 9))
$report.badDpi:=$tool.ocrFile($page; New object("dpi"; 1))
$report.badSource:=$tool.convertAsync(New object; Null; Formula(Host_asyncDone("never"; $1)))
$report.badCallback:=$tool.convertAsync($page; Null; Null)
$report.unavailable:=$failing.ocrFile($page)
$report.timeout:=$slow.ocrFile($page; New object("timeoutMs"; 500))
Host_step("batch")
$report.batch:=$tool.ocrBatch(New collection($pdf; $fixtures.file("missing.png"); $page))
$report.batchServer:=cs.Surya._SuryaServer.new().state.state
$report.folder:=$tool.convertFolder($fixtures; New object("format"; "text"; "outputFolder"; $scratch.folder("out")))
$report.folderFiles:=$scratch.folder("out").files().orderBy("fullName asc").extract("fullName")
Host_step("server")
$report.server:=New object
$report.server.start:=$tool.startServer()
$report.server.again:=$tool.startServer()
$report.server.other:=$slow.startServer()
$report.server.file:=$tool.ocrFile($page; New object("format"; "text"))
$report.server.missing:=$tool.ocrFile($fixtures.file("missing.png"))
Host_step("asynchronous jobs")
$report.async:=New object
$result:=$tool.convertAsync($page; Null; Formula(Host_asyncDone("server"; $1)))
$report.async.accepted:=$result
$report.async.server:=Host_awaitAsync("server"; 20000)
$report.async.sameJob:=($report.async.server.jobId=$result.jobId)
$report.server.stop:=$tool.stopServer()
$report.server.stopAgain:=$tool.stopServer()
$job:=$tool.convertAsync($page.getContent(); Null; Formula(Host_asyncDone("process"; $1))).jobId
$report.async.process:=Host_awaitAsync("process"; 20000)
DELAY PROCESS(Current process; 30)
$report.async.finished:=$tool.getJob($job)
$report.async.unknown:=$tool.getJob("nope")
Host_step("cancellation of a running and a queued job")
$job:=$slow.convertAsync($page; Null; Formula(Host_asyncDone("running"; $1))).jobId
$name:=$slow.convertAsync($page; Null; Formula(Host_asyncDone("queued"; $1))).jobId
DELAY PROCESS(Current process; 90)
$report.async.statusRunning:=$slow.getJob($job).value.status
$report.async.statusQueued:=$slow.getJob($name).value.status
$report.async.cancelQueued:=$slow.cancel($name)
$report.async.queued:=Host_awaitAsync("queued"; 5000)
$report.async.cancelRunning:=$slow.cancel($job)
$report.async.running:=Host_awaitAsync("running"; 5000)
Host_step("cancellation through the server")
$slow.startServer()
$job:=$slow.convertAsync($page; Null; Formula(Host_asyncDone("viaServer"; $1))).jobId
DELAY PROCESS(Current process; 60)
$slow.cancel($job)
$report.async.viaServer:=Host_awaitAsync("viaServer"; 5000)
Host_step("termination")
$job:=$slow.convertAsync($page; Null; Formula(Host_asyncDone("terminated"; $1))).jobId
DELAY PROCESS(Current process; 60)
$report.terminate:=New collection
$report.terminate.push(cs.Surya.Surya.new().terminate(5000))
$report.async.terminated:=Host_awaitAsync("terminated"; 5000)
$report.terminate.push(cs.Surya.Surya.new().terminate(5000))
$report.stateAfter:=cs.Surya._SuryaServer.new().state.state
$report.callbackCounts:=OB Copy(Storage.hostAsync.counts)
Host_step("missing executable")
$result:=cs.Surya._CLI.new("missing-cli"; $target).execute(New collection("--version"))
$report.missing:=$result
If ($result.error.code#"missing_executable")
	$report.success:=False
End if
$result:=cs.Surya._CLI.new("surya-cli"; "unsupported-arm-target").execute(New collection("--version"))
$report.unsupported:=$result
If ($result.error.code#"unsupported_architecture")
	$report.success:=False
End if
Host_step("launch failure")
$result:=cs.Surya._Process.new().execute($requestFile; New collection)
$report.launch:=$result
If ($result.error.code#"launch_failed")
	$report.success:=False
End if
Host_step("malformed protocol")
$report.protocol:=New collection
For each ($name; New collection("not json"; "true"; "null"; "1"; "[]"; "{}"; "{\"protocol\":true,\"ok\":true,\"value\":{}}"; "{\"protocol\":null,\"ok\":true,\"value\":{}}"; "{\"protocol\":2,\"ok\":true,\"value\":{}}"; "{\"protocol\":1,\"ok\":1,\"value\":{}}"; "{\"protocol\":1,\"ok\":true}"; "{\"protocol\":1,\"ok\":false}"))
	$result:=$codec.process(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0))
	$report.protocol.push($result)
	If ($result.ok)
		$report.success:=False
	End if
End for each
Host_step("File and Folder arguments")
$report.fileArgument:=$cli.execute(New collection("--input"; $page; "--format"; "text"; "--backend"; "fake"; "--fixture"; $fixtures.file("page.json")))
$report.folderArgument:=$cli.execute(New collection("model"; "list"; "--models-dir"; $scratch))
$report.folderPath:=False
If ($report.folderArgument.ok)
	$name:=$scratch.path
	If (Is Windows)
		$name:=$scratch.platformPath
	End if
	$report.folderPath:=(Position(Substring($name; 1; Length($name)-1); String(JSON Parse($report.folderArgument.stdout).directory); *)=1)
End if
$report.rejectedArguments:=New collection
Host_step("scalar arguments")
For each ($invalid; New collection(123; 1.25; True; False; Null; Current date; Current time; New collection; New object))
	$result:=cs.Surya._Process.new().execute($requestFile; New collection($invalid))
	$report.rejectedArguments.push(New object("type"; Value type($invalid); "result"; $result))
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.rejectedNul:=New collection
Host_step("NUL arguments")
For each ($name; New collection(Char(0)+"prefix"; "middle"+Char(0)+"suffix"; "trailing"+Char(0)))
	$result:=cs.Surya._Process.new().execute($requestFile; New collection($name))
	$report.rejectedNul.push($result)
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.nullFile:=cs.Surya._Process.new().execute(Null; New collection)
$report.nullArguments:=cs.Surya._Process.new().execute($requestFile; Null)
If ($report.nullFile.ok | ($report.nullFile.error.code#"invalid_argument"))
	$report.success:=False
End if
If ($report.nullArguments.ok | ($report.nullArguments.error.code#"invalid_argument"))
	$report.success:=False
End if
Host_step("end")
$report.timing:=HOST_Timing
$report.finished:=True
ON ERR CALL(HOST_PreviousHandler; ek local)
$statusFile.setText(JSON Stringify($report))
HOST_StatusFile:=Null
HOST_Phase:=""
HOST_PreviousHandler:=""
QUIT 4D
