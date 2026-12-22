// Document OCR with Surya 2.5. See Documentation/Classes/Surya.md.
//
// Every method returns {ok; value; jobId} or {ok; error:{code; message; details}; jobId}.

property settings : Object
property serverStatus : Object
property _cli : cs._CLI
property _codec : cs._SuryaCodec
property _problem : Object

Class constructor($options : Object)
	var $target : Text
	$target:="macOS-universal"
	If (Is Windows)
		$target:="Windows-x64"
	End if
	This._cli:=cs._CLI.new("surya-cli"; $target)
	This._codec:=cs._SuryaCodec.new()
	This.settings:=New object("backend"; "local"; "model"; "surya-2.5-q8"; "modelPath"; ""; "mmprojPath"; ""; "modelsPath"; ""; "backendURL"; ""; "backendModel"; ""; "apiKeyEnv"; ""; "apiKey"; ""; "fixture"; ""; "timeoutMs"; 600000; "startupTimeoutMs"; 120000; "dpi"; 192; "gpuLayers"; -1; "threads"; 0; "ctxSize"; 0; "autoStart"; False)
	This._problem:=This._merge(This.settings; $options)
	This.serverStatus:=Null
	If (This.settings.autoStart & (This._problem=Null))
		This.serverStatus:=This.startServer()
	End if

// MARK: - Information

Function version()->$result : Object
	var $process; $body : Object
	$process:=This._cli.execute(New collection("--version"))
	If (Not($process.ok))
		return This._public(This._codec.process($process))
	End if
	$body:=This._codec.parse($process.stdout)
	If ($body#Null)
		If (Value type($body.version)=Is text)
			return This._public(New object("ok"; True; "value"; $body))
		End if
	End if
	$result:=This._public(This._codec.error("internal"; "CLI response must be a JSON object"; New object("reason"; "invalid_protocol")))

Function capabilities()->$result : Object
	$result:=This._command(New collection("--capabilities"); 30; False)

Function models()->$result : Object
	$result:=This._command(New collection("model"; "list"); 30; True)

// Checks the SHA-256 of every file of the model.
Function verifyModel($model : Text)->$result : Object
	$result:=This._command(New collection("model"; "verify"; This._modelId($model)); 600; True)

// Downloads the model from Hugging Face. options: {model; acceptLicense; replace; timeoutMs}
Function fetchModel($options : Object)->$result : Object
	var $settings; $problem : Object
	var $arguments : Collection
	$settings:=New object("model"; ""; "acceptLicense"; False; "replace"; False; "timeoutMs"; 3600000)
	$problem:=This._merge($settings; $options)
	If ($problem#Null)
		return This._public($problem)
	End if
	$arguments:=New collection("model"; "fetch"; This._modelId($settings.model))
	If ($settings.acceptLicense)
		$arguments.push("--accept-license")
	End if
	If ($settings.replace)
		$arguments.push("--replace")
	End if
	$result:=This._command($arguments; $settings.timeoutMs/1000; True)

// MARK: - Synchronous recognition

Function ocrFile($file : 4D.File; $options : Object)->$result : Object
	$result:=This._recognize($file; $options; "ocr"; Null)

Function layoutFile($file : 4D.File; $options : Object)->$result : Object
	$result:=This._recognize($file; $options; "layout"; Null)

Function blockFile($file : 4D.File; $options : Object)->$result : Object
	$result:=This._recognize($file; $options; "block"; Null)

// General form: options.task selects ocr (default), layout or block.
Function convertFile($file : 4D.File; $options : Object)->$result : Object
	$result:=This._recognize($file; $options; ""; Null)

Function ocrBlob($blob : Variant; $filename : Text; $options : Object)->$result : Object
	$result:=This._fromMemory($blob; $filename; $options)

// $stream: an open 4D.FileHandle, read from its current offset to the end.
Function ocrStream($stream : 4D.FileHandle; $filename : Text; $options : Object)->$result : Object
	$result:=This._fromMemory($stream; $filename; $options)

// MARK: - Batches: one document at a time, in order, each with its own result

Function ocrBatch($files : Collection; $options : Object)->$result : Object
	$result:=This._batch($files; $options; "ocr")

Function convertBatch($files : Collection; $options : Object)->$result : Object
	$result:=This._batch($files; $options; "")

// options.recursive walks subfolders; options.outputFolder writes one file per document.
Function convertFolder($folder : 4D.Folder; $options : Object)->$result : Object
	var $rest : Object
	var $mode : Integer
	var $file : 4D.File
	var $files : Collection
	If ($folder=Null)
		return This._public(This._codec.error("invalid_request"; "A Folder is required"; New object("field"; "folder")))
	End if
	If (Not($folder.exists))
		return This._public(This._codec.error("source_not_found"; "The folder does not exist"; New object("path"; $folder.path)))
	End if
	$rest:=New object
	If ($options#Null)
		$rest:=OB Copy($options)
	End if
	$mode:=fk ignore invisible
	If (Bool($rest.recursive))
		$mode:=$mode+fk recursive
	End if
	OB REMOVE($rest; "recursive")
	$files:=New collection
	For each ($file; $folder.files($mode))
		If (New collection(".pdf"; ".png"; ".jpg"; ".jpeg"; ".tif"; ".tiff"; ".bmp"; ".webp").indexOf(Lowercase($file.extension))>=0)
			$files.push($file)
		End if
	End for each
	$result:=This._batch($files.orderBy("path asc"); $rest; "")

// MARK: - Asynchronous jobs

// $source: File or Blob. $callback: a Formula that receives the same result a
// synchronous call returns, exactly once, in the job's own worker process.
Function convertAsync($source : Variant; $options : Object; $callback : Object)->$job : Object
	var $plan : Object
	var $jobId; $worker; $folder : Text
	var $valid : Boolean
	$valid:=False
	If ($callback#Null)
		$valid:=OB Instance of($callback; 4D.Function)
	End if
	If (Not($valid))
		return This._public(This._codec.error("invalid_options"; "convertAsync needs a callback Formula"; New object("field"; "callback")))
	End if
	$plan:=This._plan($source; ""; $options; "")
	If (Not($plan.ok))
		return This._public($plan)
	End if
	$jobId:=Lowercase(Generate UUID)
	$worker:="surya_job_"+$jobId
	$folder:=""
	If ($plan.folder#Null)
		$folder:=$plan.folder.platformPath
	End if
	If (Not(cs._SuryaJobs.new().register($jobId; $worker; $folder)))
		cs._SuryaJobs.new().discard($folder)
		return This._public(This._codec.error("busy"; "Too many jobs are waiting"; New object("capacity"; 16)))
	End if
	CALL WORKER($worker; Formula(cs.Surya.new($1)._runJob($2; $3; $4; $5)); This._portable(); $jobId; $plan.request; $folder; $callback)
	$job:=New object("ok"; True; "jobId"; $jobId; "status"; "queued")

// {ok; value:{status; createdAt; ...; result}; jobId}
Function getJob($jobId : Text)->$result : Object
	var $job; $value : Object
	$job:=cs._SuryaJobs.new().get($jobId)
	If ($job=Null)
		$result:=This._public(This._codec.error("invalid_request"; "No job has this id"; New object("reason"; "unknown_job")))
	Else
		$value:=New object("status"; $job.status; "createdAt"; $job.createdAt; "startedAt"; $job.startedAt; "finishedAt"; $job.finishedAt; "result"; Null)
		If (Value type($job.result)=Is text)
			$value.result:=JSON Parse($job.result)
		End if
		$result:=New object("ok"; True; "value"; $value)
	End if
	$result.jobId:=$jobId

Function cancel($jobId : Text)->$result : Object
	var $jobs : cs._SuryaJobs
	$jobs:=cs._SuryaJobs.new()
	If ($jobs.get($jobId)=Null)
		$result:=This._public(This._codec.error("invalid_request"; "No job has this id"; New object("reason"; "unknown_job")))
	Else
		$result:=New object("ok"; True; "value"; New object("cancelled"; $jobs.cancel($jobId)))
	End if
	$result.jobId:=$jobId

// MARK: - Server lifecycle

// Keeps the model loaded between calls. options: {startupTimeoutMs}
Function startServer($options : Object)->$result : Object
	var $settings; $problem : Object
	If (This._problem#Null)
		return This._public(OB Copy(This._problem))
	End if
	$settings:=New object("startupTimeoutMs"; This.settings.startupTimeoutMs)
	$problem:=This._merge($settings; $options)
	If ($problem#Null)
		return This._public($problem)
	End if
	$result:=cs._SuryaServer.new().start(This._cli; This._backend(); This._secrets(); This._signature(); $settings.startupTimeoutMs)
	If (Not($result.ok))
		If (cs._SuryaCodec.new().known($result.error.code)=False)
			$result:=This._codec.process($result)
		End if
	End if
	$result:=This._public($result)

Function stopServer()->$result : Object
	$result:=This._public(cs._SuryaServer.new().stop(30000))

// Cancels every job, then stops the server. Safe to repeat; never touches an
// external inference service. Call it from the host's On Exit method.
Function terminate($timeoutMs : Integer)->$result : Object
	var $wait : Integer
	var $summary : Object
	$wait:=5000
	If (Count parameters>=1)
		$wait:=$timeoutMs
	End if
	$summary:=cs._SuryaJobs.new().terminate($wait)
	cs._SuryaServer.new().stop(0)
	$result:=This._public(New object("ok"; True; "value"; $summary))

// MARK: - Internal

Function _public($result : Object)->$public : Object
	$public:=$result
	$public.jobId:=Null

Function _modelId($model : Text)->$id : Text
	$id:=$model
	If ($id="")
		$id:=This.settings.model
	End if

// Copies known options over the defaults; returns an error result or Null.
Function _merge($defaults : Object; $options : Object)->$problem : Object
	var $key; $kind : Text
	var $known : Collection
	If ($options=Null)
		return Null
	End if
	$known:=OB Keys($defaults)
	For each ($key; $options)
		If ($known.indexOf($key)<0)
			return This._codec.error("invalid_options"; "Unknown option: "+$key; New object("field"; $key))
		End if
		If ($options[$key]#Null)
			Case of
				: (Value type($defaults[$key])=Is text)
					$kind:=Choose(Value type($options[$key])=Is text; ""; "text")
				: (Value type($defaults[$key])=Is Boolean)
					$kind:=Choose(Value type($options[$key])=Is Boolean; ""; "a Boolean")
				Else
					$kind:=Choose((Value type($options[$key])=Is real) | (Value type($options[$key])=Is longint); ""; "a number")
			End case
			If ($kind#"")
				return This._codec.error("invalid_options"; $key+" must be "+$kind; New object("field"; $key))
			End if
			$defaults[$key]:=$options[$key]
		End if
	End for each
	return Null

// Settings for the job worker: no automatic server start there.
Function _portable()->$settings : Object
	$settings:=OB Copy(This.settings)
	$settings.autoStart:=False

// Backend arguments. Secrets never appear here: see _secrets().
Function _backend()->$arguments : Collection
	var $s : Object
	$s:=This.settings
	$arguments:=New collection("--backend"; $s.backend)
	Case of
		: ($s.backend="http")
			$arguments.push("--inference-url"; $s.backendURL)
			If ($s.backendModel#"")
				$arguments.push("--inference-model"; $s.backendModel)
			End if
			If (($s.apiKeyEnv#"") & ($s.apiKey=""))
				$arguments.push("--api-key-env"; $s.apiKeyEnv)
			End if
		: ($s.backend="fake")
			$arguments.push("--fixture"; $s.fixture)
		Else
			If ($s.modelPath#"")
				$arguments.push("--model"; $s.modelPath; "--mmproj"; $s.mmprojPath)
			Else
				$arguments.push("--model"; $s.model)
			End if
			If ($s.modelsPath#"")
				$arguments.push("--models-dir"; $s.modelsPath)
			End if
			$arguments.push("--gpu-layers"; String($s.gpuLayers); "--threads"; String($s.threads))
			If ($s.ctxSize#0)
				$arguments.push("--ctx-size"; String($s.ctxSize))
			End if
	End case

// Sent to the CLI as the first line of its standard input.
Function _secrets()->$secrets : Object
	$secrets:=New object
	If (This.settings.apiKey#"")
		$secrets.api_key:=This.settings.apiKey
	End if

Function _signature()->$signature : Text
	$signature:=JSON Stringify(This._backend())+Generate digest(This.settings.apiKey; SHA256 digest)

Function _command($arguments : Collection; $timeout : Real; $models : Boolean)->$result : Object
	var $process; $value : Object
	If (This._problem#Null)
		return This._public(OB Copy(This._problem))
	End if
	If ($models & (This.settings.modelsPath#""))
		$arguments.push("--models-dir"; This.settings.modelsPath)
	End if
	$process:=This._cli.run($arguments; New object("timeout"; $timeout; "grace"; 0))
	If (Not($process.ok))
		return This._public(This._codec.process($process))
	End if
	$value:=This._codec.parse($process.stdout)
	If ($value=Null)
		$result:=This._codec.error("internal"; "CLI response must be a JSON object"; New object("reason"; "invalid_protocol"))
	Else
		$result:=New object("ok"; True; "value"; $value)
	End if
	$result:=This._public($result)

// Builds the protocol request; Blob and stream sources go to a private temporary file.
// Returns {ok; request; folder}.
Function _plan($source : Variant; $filename : Text; $options : Object; $task : Text)->$plan : Object
	var $o; $problem; $request; $protocol : Object
	var $file : 4D.File
	var $folder : 4D.Folder
	var $region; $output : Variant
	var $kind : Text
	If (This._problem#Null)
		return OB Copy(This._problem)
	End if
	$o:=New object("task"; "ocr"; "format"; "json"; "timeoutMs"; This.settings.timeoutMs; "dpi"; This.settings.dpi; "pages"; ""; "password"; ""; "maxTokens"; 0; "retries"; 3; "blockMode"; False; "overwrite"; False)
	If ($options#Null)
		$problem:=OB Copy($options)
		$region:=$options.region
		$output:=$options.outputFile
		OB REMOVE($problem; "region")
		OB REMOVE($problem; "outputFile")
		$problem:=This._merge($o; $problem)
		If ($problem#Null)
			return $problem
		End if
	End if
	If ($task#"")
		$o.task:=$task
	End if
	$protocol:=New object("timeout_ms"; $o.timeoutMs; "dpi"; $o.dpi; "max_tokens"; $o.maxTokens; "retries"; $o.retries; "block_mode"; $o.blockMode)
	If ($o.pages#"")
		$protocol.pages:=$o.pages
	End if
	If ($o.password#"")
		$protocol.password:=$o.password
	End if
	If (($region#Null) & (Value type($region)#Is undefined))
		$protocol.region:=$region
	End if
	$request:=New object("protocol"; 1; "id"; Lowercase(Generate UUID); "task"; $o.task; "options"; $protocol; "output"; New object("format"; $o.format; "overwrite"; $o.overwrite))
	If (($output#Null) & (Value type($output)#Is undefined))
		$file:=Null
		If (Value type($output)=Is object)
			If (OB Instance of($output; 4D.File))
				$file:=$output
			End if
		End if
		If ($file=Null)
			return This._codec.error("invalid_options"; "outputFile must be a File"; New object("field"; "outputFile"))
		End if
		$request.output.path:=This._path($file)
		$file:=Null
	End if
	$kind:=""
	Case of
		: (Value type($source)=Is BLOB)
			$kind:="memory"
		: (Value type($source)=Is object)
			If ($source#Null)
				Case of
					: (OB Instance of($source; 4D.File))
						$kind:="file"
					: (OB Instance of($source; 4D.Blob))
						$kind:="memory"
					: (OB Instance of($source; 4D.FileHandle))
						$kind:="stream"
				End case
			End if
	End case
	Case of
		: ($kind="")
			return This._codec.error("invalid_request"; "The source must be a File, Blob or FileHandle"; New object("field"; "source"))
		: ($kind="file")
			$request.source:=New object("path"; This._path($source))
		Else
			$folder:=Folder(Temporary folder; fk platform path).folder("surya-"+Generate UUID)
			$folder.create()
			$file:=$folder.file("source"+This._extension($filename))
			$problem:=This._spool($source; $kind; $file)
			If ($problem#Null)
				$folder.delete(Delete with contents)
				return $problem
			End if
			$request.source:=New object("path"; This._path($file))
	End case
	$plan:=New object("ok"; True; "request"; $request; "folder"; $folder)

Function _path($file : Object)->$path : Text
	$path:=File($file.platformPath; fk platform path).path
	If (Is Windows)
		$path:=$file.platformPath
	End if

// Only a plain extension survives: the CLI identifies documents by content.
Function _extension($filename : Text)->$extension : Text
	var $dot : Integer
	$extension:=""
	$dot:=Length($filename)
	While (($dot>0) & (Substring($filename; $dot; 1)#"."))
		$dot:=$dot-1
	End while
	If ($dot>0)
		$extension:=Substring($filename; $dot)
		If (Not(Match regex("^\\.[A-Za-z0-9]{1,10}$"; $extension)))
			$extension:=""
		End if
	End if

// Bounded copies: 16 MiB at a time, never base64.
Function _spool($source : Variant; $kind : Text; $file : 4D.File)->$problem : Object
	var $limit; $written; $size : Real
	var $handle : 4D.FileHandle
	var $chunk : 4D.Blob
	var $content : 4D.Blob
	$limit:=512*1024*1024
	If ($kind="stream")
		$file.create()
		$handle:=$file.open("write")
		$written:=0
		Repeat
			$chunk:=$source.readBlob(16*1024*1024)
			$size:=0
			If ($chunk#Null)
				$size:=$chunk.size
			End if
			If ($size>0)
				$handle.writeBlob($chunk)
				$written:=$written+$size
			End if
		Until (($size=0) | ($written>$limit))
		$handle:=Null
	Else
		If (Value type($source)=Is BLOB)
			$content:=4D.Blob.new($source)
		Else
			$content:=$source
		End if
		$written:=$content.size
		If ($written<=$limit)
			$file.setContent($content)
		End if
	End if
	If ($written>$limit)
		return This._codec.error("source_too_large"; "The document exceeds the configured limit"; New object("bytes"; $written; "limit"; $limit))
	End if
	return Null

Function _recognize($file : Object; $options : Object; $task : Text; $shouldStop : Object)->$result : Object
	var $plan : Object
	If ($file=Null)
		return This._public(This._codec.error("invalid_request"; "A File is required"; New object("field"; "file")))
	End if
	$plan:=This._plan($file; ""; $options; $task)
	If ($plan.ok)
		$result:=This._perform($plan.request; $shouldStop)
	Else
		$result:=$plan
	End if
	$result:=This._public($result)

Function _fromMemory($source : Variant; $filename : Text; $options : Object)->$result : Object
	var $plan : Object
	$plan:=This._plan($source; $filename; $options; "")
	If ($plan.ok)
		$result:=This._perform($plan.request; Null)
		If ($plan.folder#Null)
			$plan.folder.delete(Delete with contents)
		End if
	Else
		$result:=$plan
	End if
	$result:=This._public($result)

// A running server with the same backend is used; otherwise one process per document.
Function _perform($request : Object; $shouldStop : Object)->$result : Object
	var $server : cs._SuryaServer
	$server:=cs._SuryaServer.new()
	If ($server.serves(This._signature()))
		$result:=$server.exchange($request; $shouldStop; $request.options.timeout_ms)
		If (Value type($result.protocol)#Is undefined)
			$result:=This._codec.envelope($result)
		End if
	Else
		$result:=This._codec.process(This._oneShot($request; $shouldStop))
	End if

// The request travels on standard input, so passwords never reach the disk or
// the process list.
Function _oneShot($request : Object; $shouldStop : Object)->$process : Object
	var $settings : Object
	$settings:=New object("stdin"; JSON Stringify(This._secrets())+Char(Line feed)+JSON Stringify($request); "timeout"; (($request.options.timeout_ms+This.settings.startupTimeoutMs)/1000)+10; "grace"; 0)
	If ($shouldStop#Null)
		$settings.shouldStop:=$shouldStop
	End if
	$process:=This._cli.run(New collection("--request"; "-"; "--secrets-stdin"; "--startup-timeout-ms"; String(This.settings.startupTimeoutMs)).combine(This._backend()); $settings)

Function _batch($files : Collection; $options : Object; $task : Text)->$result : Object
	var $file; $folder : Variant
	var $rest; $one; $item; $server : Object
	var $documents : Collection
	var $succeeded : Integer
	var $started : Boolean
	var $format : Text
	If ($files=Null)
		return This._public(This._codec.error("invalid_request"; "A Collection of File is required"; New object("field"; "files")))
	End if
	$rest:=New object
	If ($options#Null)
		$rest:=OB Copy($options)
		$folder:=$options.outputFolder
	End if
	OB REMOVE($rest; "outputFolder")
	If (($folder#Null) & (Value type($folder)#Is undefined))
		If (Value type($folder)#Is object)
			return This._public(This._codec.error("invalid_options"; "outputFolder must be a Folder"; New object("field"; "outputFolder")))
		End if
		If (Not(OB Instance of($folder; 4D.Folder)))
			return This._public(This._codec.error("invalid_options"; "outputFolder must be a Folder"; New object("field"; "outputFolder")))
		End if
		If (Not($folder.exists))
			$folder.create()
		End if
	Else
		$folder:=Null
	End if
	// Several documents share one loaded model.
	$started:=False
	If (($files.length>1) & (This._problem=Null))
		$server:=cs._SuryaServer.new()
		If ($server.state.state="stopped")
			$started:=This.startServer().ok
		End if
	End if
	$documents:=New collection
	$succeeded:=0
	For each ($file; $files)
		$one:=OB Copy($rest)
		$item:=New object("path"; Null)
		If (Value type($file)=Is object)
			If ($file#Null)
				If (OB Instance of($file; 4D.File))
					$item.path:=This._path($file)
				End if
			End if
		End if
		If ($item.path=Null)
			$one:=This._codec.error("invalid_request"; "Every batch item must be a File"; New object("field"; "files"))
		Else
			If ($folder#Null)
				$format:=String($rest.format)
				$format:=Choose(($format="") | ($format="json"); "json"; Choose($format="text"; "txt"; Choose($format="markdown"; "md"; "html")))
				$one.outputFile:=$folder.file($file.fullName+"."+$format)
			End if
			$one:=This._recognize($file; $one; $task; Null)
		End if
		$item.ok:=$one.ok
		If ($one.ok)
			$item.value:=$one.value
			$succeeded:=$succeeded+1
		Else
			$item.error:=$one.error
		End if
		$documents.push($item)
	End for each
	If ($started)
		This.stopServer()
	End if
	$result:=This._public(New object("ok"; True; "value"; New object("documents"; $documents; "succeeded"; $succeeded; "failed"; $documents.length-$succeeded)))

// Runs in the job's own worker process.
Function _runJob($jobId : Text; $request : Object; $folder : Text; $callback : Object)
	var $jobs : cs._SuryaJobs
	var $result : Object
	var $previous : Text
	var CLI_LastErrors : Collection
	$jobs:=cs._SuryaJobs.new()
	If ($jobs.awaitTurn($jobId))
		$result:=This._perform($request; Formula(cs._SuryaJobs.new().stopRequested($jobId)))
	Else
		$result:=This._codec.error("cancelled"; "The request was cancelled"; Null)
	End if
	$jobs.discard($folder)
	$result.jobId:=$jobId
	// The callback runs exactly once; its own errors are contained here.
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$callback.call(Null; $result)
	ON ERR CALL($previous; ek local)
	CLI_LastErrors:=Null
	$jobs.finish($jobId; $result)
	KILL WORKER
