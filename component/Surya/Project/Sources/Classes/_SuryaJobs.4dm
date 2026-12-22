// Process-wide registry of asynchronous jobs, in Storage.surya_4d.jobs.
//
// Every read-modify-write happens inside Use(...)/End use, so callers, job
// workers and terminate() may run in different processes. Entries hold only
// sharable scalars; a finished result is kept as JSON text for getJob().
//
//   jobs[jobId] = {jobId; seq; status; createdAt; startedAt; finishedAt;
//                  cancel; worker; folder; result}
//
// status: queued -> running -> succeeded | failed | cancelled

Function get registry()->$registry : Object
	If (Storage.surya_4d=Null)
		Use (Storage)
			If (Storage.surya_4d=Null)
				Storage.surya_4d:=New shared object("seq"; 0; "jobs"; New shared object; "server"; New shared object("state"; "stopped"))
			End if
		End use
	End if
	$registry:=Storage.surya_4d

Function register($jobId : Text; $worker : Text; $folder : Text)->$accepted : Boolean
	var $registry; $jobs : Object
	var $key : Text
	var $active : Integer
	$registry:=This.registry
	$jobs:=$registry.jobs
	$accepted:=False
	Use ($jobs)
		For each ($key; $jobs)
			If (($jobs[$key].status="queued") | ($jobs[$key].status="running"))
				$active:=$active+1
			End if
		End for each
		If ($active<16)
			$jobs[$jobId]:=New shared object("jobId"; $jobId; "seq"; This._next(); "status"; "queued"; "createdAt"; Timestamp; "cancel"; False; "worker"; $worker; "folder"; $folder)
			$accepted:=True
		End if
	End use

Function _next()->$seq : Integer
	var $registry : Object
	$registry:=This.registry
	Use ($registry)
		$registry.seq:=$registry.seq+1
		$seq:=$registry.seq
	End use

Function stopRequested($jobId : Text)->$stop : Boolean
	var $job : Object
	$job:=This.registry.jobs[$jobId]
	If ($job=Null)
		$stop:=True  // removed by terminate()
	Else
		$stop:=Bool($job.cancel)
	End if

// One active document at a time: waits for every earlier job. Returns False
// when the job was cancelled while it waited.
Function awaitTurn($jobId : Text)->$ready : Boolean
	var $jobs; $job; $other : Object
	var $key : Text
	var $blocked; $stop : Boolean
	$jobs:=This.registry.jobs
	Repeat
		$blocked:=False
		$stop:=False
		Use ($jobs)
			$job:=$jobs[$jobId]
			If ($job=Null)
				$stop:=True
			Else
				$stop:=$job.cancel
				If (Not($stop))
					For each ($key; $jobs)
						$other:=$jobs[$key]
						If ($other.seq<$job.seq)
							If (($other.status="queued") | ($other.status="running"))
								$blocked:=True
							End if
						End if
					End for each
					If (Not($blocked))
						$job.status:="running"
						$job.startedAt:=Timestamp
					End if
				End if
			End if
		End use
		If ($blocked & Not($stop))
			DELAY PROCESS(Current process; 6)
		End if
	Until (Not($blocked) | $stop)
	$ready:=Not($stop)

// Publishes the result and drops the oldest finished jobs beyond 64.
Function finish($jobId : Text; $result : Object)
	var $jobs; $job : Object
	var $status; $key; $oldest : Text
	var $finished : Integer
	$status:="succeeded"
	If (Not($result.ok))
		$status:="failed"
		If ($result.error.code="cancelled")
			$status:="cancelled"
		End if
	End if
	$jobs:=This.registry.jobs
	Use ($jobs)
		$job:=$jobs[$jobId]
		If ($job#Null)
			$job.status:=$status
			$job.finishedAt:=Timestamp
			$job.result:=JSON Stringify($result)
		End if
		$finished:=0
		$oldest:=""
		For each ($key; $jobs)
			$job:=$jobs[$key]
			If (($job.status#"queued") & ($job.status#"running"))
				$finished:=$finished+1
				If ($oldest="")
					$oldest:=$key
				Else
					If ($job.seq<$jobs[$oldest].seq)
						$oldest:=$key
					End if
				End if
			End if
		End for each
		If ($finished>64)
			OB REMOVE($jobs; $oldest)
		End if
	End use

Function get($jobId : Text)->$summary : Object
	var $jobs; $job : Object
	$jobs:=This.registry.jobs
	Use ($jobs)
		$job:=$jobs[$jobId]
		If ($job#Null)
			$summary:=OB Copy($job)
		End if
	End use

Function cancel($jobId : Text)->$cancelled : Boolean
	var $jobs; $job : Object
	$cancelled:=False
	$jobs:=This.registry.jobs
	Use ($jobs)
		$job:=$jobs[$jobId]
		If ($job#Null)
			If ((($job.status="queued") | ($job.status="running")) & Not($job.cancel))
				$job.cancel:=True
				$cancelled:=True
			End if
		End if
	End use

Function active()->$ids : Collection
	var $jobs : Object
	var $key : Text
	$ids:=New collection
	$jobs:=This.registry.jobs
	Use ($jobs)
		For each ($key; $jobs)
			If (($jobs[$key].status="queued") | ($jobs[$key].status="running"))
				$ids.push($key)
			End if
		End for each
	End use

// Cancels every job and waits a finite time for the callbacks to be delivered.
// Workers that do not finish in time are killed and their files removed.
Function terminate($waitMs : Integer)->$summary : Object
	var $ids; $left : Collection
	var $key : Text
	var $job; $jobs : Object
	var $started : Integer
	$ids:=This.active()
	For each ($key; $ids)
		This.cancel($key)
	End for each
	$started:=Milliseconds
	$left:=This.active()
	While (($left.length>0) & ((Milliseconds-$started)<$waitMs))
		DELAY PROCESS(Current process; 6)
		$left:=This.active()
	End while
	$jobs:=This.registry.jobs
	For each ($key; $left)
		$job:=This.get($key)
		Use ($jobs)
			OB REMOVE($jobs; $key)
		End use
		If ($job#Null)
			KILL WORKER($job.worker)
			This.discard($job.folder)
		End if
	End for each
	$summary:=New object("cancelled"; $ids.length; "forced"; $left.length)

Function discard($path : Text)
	var $folder : 4D.Folder
	If ($path#"")
		$folder:=Folder($path; fk platform path)
		If ($folder.exists)
			$folder.delete(Delete with contents)
		End if
	End if
