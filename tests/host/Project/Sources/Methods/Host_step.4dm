//%attributes = {"invisible":true}
// Names the running phase for Host_error and records when it started.
#DECLARE($name : Text)
var HOST_Phase : Text
var HOST_Timing : Collection
HOST_Phase:=$name
If (HOST_Timing=Null)
	HOST_Timing:=New collection
End if
HOST_Timing.push(New object("phase"; $name; "ms"; Milliseconds))
