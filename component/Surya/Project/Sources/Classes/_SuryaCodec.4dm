// Protocol 1 decoding shared by the process and HTTP transports.

// Null unless $text is a JSON object.
Function parse($text : Text)->$object : Object
	var $payload : Variant
	var $previous : Text
	var $errors : Collection
	var CLI_LastErrors : Collection
	If ($text="")
		return Null
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($text)
	ON ERR CALL($previous; ek local)
	$errors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If ($errors=Null)
		If (Value type($payload)=Is object)
			$object:=$payload
		End if
	End if

// {ok; value} or {ok; error} from an envelope; rejects any other shape.
Function envelope($body : Object)->$result : Object
	var $supported : Boolean
	$supported:=False
	If ($body#Null)
		If ((Value type($body.protocol)=Is real) | (Value type($body.protocol)=Is longint))
			$supported:=($body.protocol=1)
		End if
	End if
	If (Not($supported))
		return This.error("internal"; "Unsupported CLI protocol version"; New object("reason"; "invalid_protocol"))
	End if
	If (Value type($body.ok)=Is Boolean)
		If ($body.ok)
			If (Value type($body.value)=Is object)
				return New object("ok"; True; "value"; $body.value)
			End if
		Else
			If (Value type($body.error)=Is object)
				If (Value type($body.error.code)=Is text)
					return New object("ok"; False; "error"; $body.error)
				End if
			End if
		End if
	End if
	$result:=This.error("internal"; "The CLI response is not a protocol envelope"; New object("reason"; "invalid_protocol"))

// Process results: an envelope on stdout wins over the process diagnosis.
Function process($process : Object)->$result : Object
	var $body; $details : Object
	var $code : Text
	If (Value type($process.stdout)=Is text)
		If ($process.stdout#"")
			$body:=This.parse($process.stdout)
			If (($body#Null) | $process.ok)
				$result:=This.envelope($body)
				If ($result.ok & Not($process.ok))
					$result:=This.error("internal"; "The CLI reported success but exited abnormally"; New object("reason"; $process.error.code))
				End if
				return $result
			End if
		End if
	End if
	If (Value type($process.stderr)=Is text)
		$body:=This.parse($process.stderr)
		If ($body#Null)
			return This.envelope($body)
		End if
	End if
	If ($process.ok)
		return This.error("internal"; "The CLI returned nothing"; New object("reason"; "invalid_protocol"))
	End if
	Case of
		: ($process.error.code="process_timeout")
			$code:="timeout"
		: ($process.error.code="process_cancelled")
			$code:="cancelled"
		: (($process.error.code="missing_executable") | ($process.error.code="unsupported_architecture") | ($process.error.code="unsupported_platform") | ($process.error.code="launch_failed"))
			$code:="backend_unavailable"
		: ($process.error.code="invalid_argument")
			$code:="invalid_options"
		Else
			$code:="internal"
	End case
	$details:=New object("reason"; $process.error.code)
	If ($process.exitCode#Null)
		$details.exitCode:=$process.exitCode
	End if
	$result:=This.error($code; $process.error.message; $details)

Function error($code : Text; $message : Text; $details : Object)->$result : Object
	$result:=New object("ok"; False; "error"; New object("code"; $code; "message"; $message; "details"; New object))
	If ($details#Null)
		$result.error.details:=$details
	End if

Function known($code : Text)->$known : Boolean
	$known:=New collection("invalid_request"; "invalid_options"; "unsupported_task"; "unsupported_format"; "unsupported_input"; "source_not_found"; "source_unreadable"; "source_too_large"; "model_missing"; "model_mismatch"; "backend_unavailable"; "inference_failed"; "timeout"; "cancelled"; "busy"; "internal").indexOf($code)>=0
