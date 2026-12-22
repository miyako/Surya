// Lifecycle and transport of the persistent local server.
//
// One server per 4D application. Its SystemWorker lives in the worker process
// "surya_server"; Storage.surya_4d.server publishes only scalars:
//   {state: stopped | starting | ready | failed; port; token; signature; detail}
// The server listens on loopback with a random port and token, and stops by
// itself when its standard input closes, so it cannot outlive 4D.

Function get state()->$state : Object
	$state:=cs._SuryaJobs.new().registry.server

Function publish($values : Object)
	var $state : Object
	var $key : Text
	$state:=This.state
	Use ($state)
		For each ($key; $values)
			$state[$key]:=$values[$key]
		End for each
	End use

// True when a ready server was started with the same backend configuration.
Function serves($signature : Text)->$serves : Boolean
	var $state : Object
	$state:=This.state
	$serves:=False
	If ($state.state="ready")
		$serves:=(Compare strings($state.signature; $signature; sk strict)=0)
	End if

Function start($cli : cs._CLI; $arguments : Collection; $secrets : Object; $signature : Text; $timeoutMs : Real)->$result : Object
	var $state; $resolved; $ready : Object
	var $folder : 4D.Folder
	var $readyFile : 4D.File
	var $claimed : Boolean
	var $started : Integer
	var $token : Text
	var $command : Collection
	$state:=This.state
	$claimed:=False
	Use ($state)
		If (($state.state="stopped") | ($state.state="failed"))
			$state.state:="starting"
			$claimed:=True
		End if
	End use
	If (Not($claimed))
		If (This.serves($signature))
			return New object("ok"; True; "value"; New object("status"; "ready"; "port"; $state.port; "started"; False))
		End if
		return New object("ok"; False; "error"; New object("code"; "busy"; "message"; "A server with another configuration is running; call stopServer() first"; "details"; New object("state"; $state.state)))
	End if
	$resolved:=$cli.resolve()
	If (Not($resolved.ok))
		This.publish(New object("state"; "stopped"))
		return $resolved
	End if
	$token:=Generate UUID+Generate UUID
	$folder:=Folder(Temporary folder; fk platform path).folder("surya-"+Generate UUID)
	$folder.create()
	$readyFile:=$folder.file("ready.json")
	$command:=New collection("--serve"; "--http"; "127.0.0.1:0"; "--secrets-stdin"; "--exit-on-stdin-eof"; "--ready-file"; $readyFile; "--startup-timeout-ms"; String($timeoutMs)).combine($arguments)
	$secrets.token:=$token
	This.publish(New object("token"; $token; "signature"; $signature; "port"; 0; "detail"; ""))
	CALL WORKER("surya_server"; Formula(cs._SuryaServer.new()._open($1; $2; $3)); $resolved.file.platformPath; $command; JSON Stringify($secrets))
	$started:=Milliseconds
	Repeat
		DELAY PROCESS(Current process; 6)
		If ($readyFile.exists)
			$ready:=Null
			If ($readyFile.size>0)
				$ready:=JSON Parse($readyFile.getText("UTF-8"))
			End if
			If ($ready#Null)
				This.publish(New object("state"; "ready"; "port"; $ready.port))
			End if
		Else
			CALL WORKER("surya_server"; Formula(cs._SuryaServer.new()._check()))
		End if
	Until (($state.state#"starting") | ((Milliseconds-$started)>($timeoutMs+5000)))
	$folder.delete(Delete with contents)
	Case of
		: ($state.state="ready")
			$result:=New object("ok"; True; "value"; New object("status"; "ready"; "port"; $state.port; "started"; True))
		: ($state.state="failed")
			$result:=This._failure($state.detail)
			This.publish(New object("state"; "stopped"))
		Else
			CALL WORKER("surya_server"; Formula(cs._SuryaServer.new()._close(0)))
			$result:=New object("ok"; False; "error"; New object("code"; "timeout"; "message"; "The server did not become ready in time"; "details"; New object("stage"; "startup"; "limit_ms"; $timeoutMs)))
	End case

// The CLI writes one JSON error envelope to stderr when it cannot start.
Function _failure($detail : Text)->$result : Object
	var $envelope : Object
	$envelope:=cs._SuryaCodec.new().parse($detail)
	If ($envelope#Null)
		If (Value type($envelope.error)=Is object)
			return New object("ok"; False; "error"; $envelope.error)
		End if
	End if
	$result:=New object("ok"; False; "error"; New object("code"; "backend_unavailable"; "message"; "The server stopped while starting"; "details"; New object("reason"; $detail)))

// Stops our own server only; an external inference service is never touched.
Function stop($graceMs : Integer)->$result : Object
	var $state : Object
	var $started : Integer
	$state:=This.state
	If ($state.state="stopped")
		return New object("ok"; True; "value"; New object("status"; "stopped"; "stopped"; False))
	End if
	If ($state.state="ready")
		This.send(HTTP POST method; "/v1/shutdown"; New object("grace_ms"; $graceMs); 5)
	End if
	CALL WORKER("surya_server"; Formula(cs._SuryaServer.new()._close($1)); $graceMs)
	$started:=Milliseconds
	While (($state.state#"stopped") & ((Milliseconds-$started)<($graceMs+12000)))
		DELAY PROCESS(Current process; 6)
	End while
	If ($state.state#"stopped")
		KILL WORKER("surya_server")
		This.publish(New object("state"; "stopped"; "token"; ""; "port"; 0))
	End if
	$result:=New object("ok"; True; "value"; New object("status"; "stopped"; "stopped"; True))

// MARK: - HTTP

// {ok; status; body} or a normalized error.
Function send($method : Text; $path : Text; $body : Object; $timeout : Real)->$result : Object
	var $state; $options; $payload : Object
	var $request : 4D.HTTPRequest
	var $previous : Text
	var CLI_LastErrors : Collection
	$state:=This.state
	$options:=New object("method"; $method; "dataType"; "text"; "timeout"; $timeout; "headers"; New object("Authorization"; "Bearer "+$state.token; "Accept"; "application/json"))
	If ($body#Null)
		$options.headers["Content-Type"]:="application/json"
		$options.body:=JSON Stringify($body)
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$request:=4D.HTTPRequest.new("http://127.0.0.1:"+String($state.port)+$path; $options)
	If ($request#Null)
		$request.wait($timeout+1)
	End if
	ON ERR CALL($previous; ek local)
	CLI_LastErrors:=Null
	If ($request#Null)
		If ($request.response#Null)
			If (Value type($request.response.body)=Is text)
				$payload:=cs._SuryaCodec.new().parse($request.response.body)
			End if
		End if
	End if
	If ($payload=Null)
		return New object("ok"; False; "error"; New object("code"; "backend_unavailable"; "message"; "The local server did not answer"; "details"; New object("path"; $path)))
	End if
	$result:=New object("ok"; True; "body"; $payload)

// Runs one request as a server job so that it can be cancelled while it runs.
Function exchange($request : Object; $shouldStop : Object; $timeoutMs : Real)->$envelope : Object
	var $reply; $value : Object
	var $job : Text
	var $started; $misses : Integer
	var $stopping : Boolean
	$reply:=This.send(HTTP POST method; "/v1/jobs"; $request; 10)
	If (Not($reply.ok))
		return $reply
	End if
	If (Not(Bool($reply.body.ok)))
		return $reply.body
	End if
	$job:=$reply.body.value.job
	$started:=Milliseconds
	Repeat
		$reply:=This.send(HTTP GET method; "/v1/jobs/"+$job+"?wait_ms=400"; Null; 10)
		If ($reply.ok)
			$misses:=0
			If (Not(Bool($reply.body.ok)))
				return $reply.body
			End if
			$value:=$reply.body.value
			If (Value type($value.response)=Is object)
				return $value.response
			End if
		Else
			$misses:=$misses+1
			If ($misses>=3)
				return $reply
			End if
		End if
		If (Not($stopping) & ($shouldStop#Null))
			If (Bool($shouldStop.call()))
				$stopping:=True
				This.send(HTTP POST method; "/v1/jobs/"+$job+"/cancel"; Null; 5)
			End if
		End if
	Until (False)

// MARK: - Runs in the "surya_server" worker

// 4D replaces the whole environment when a system worker gets "variables", so
// secrets travel on standard input instead.
Function _open($path : Text; $command : Collection; $secrets : Text)
	var $process : cs._Process
	var $file : 4D.File
	var $built; $launched : Object
	var SURYA_Server : 4D.SystemWorker
	$file:=File($path; fk platform path)
	$process:=cs._Process.new()
	$built:=$process._command($file; $command)
	If ($built.ok)
		$launched:=$process._launch($built.command; New object("dataType"; "text"; "encoding"; "UTF-8"; "hideWindow"; True; "currentDirectory"; $file.parent))
	Else
		$launched:=$built
	End if
	If ($launched.ok)
		SURYA_Server:=$launched.worker
		SURYA_Server.postMessage($secrets+Char(Line feed))
	Else
		This.publish(New object("state"; "failed"; "detail"; JSON Stringify($launched)))
	End if

Function _check()
	var SURYA_Server : 4D.SystemWorker
	If (SURYA_Server#Null)
		If (SURYA_Server.terminated)
			This.publish(New object("state"; "failed"; "detail"; String(SURYA_Server.responseError)))
			SURYA_Server:=Null
		End if
	End if

Function _close($graceMs : Integer)
	var SURYA_Server : 4D.SystemWorker
	If (SURYA_Server#Null)
		SURYA_Server.wait(($graceMs/1000)+1)
		If (Not(SURYA_Server.terminated))
			SURYA_Server.closeInput()
			SURYA_Server.wait(5)
		End if
		If (Not(SURYA_Server.terminated))
			SURYA_Server.terminate()
			SURYA_Server.wait(5)
		End if
		SURYA_Server:=Null
	End if
	This.publish(New object("state"; "stopped"; "token"; ""; "port"; 0))
	KILL WORKER
