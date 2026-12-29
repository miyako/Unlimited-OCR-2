property _cli : cs._CLI

Class constructor($target : Text)
	This._cli:=cs._CLI.new("unlimitedocr2"; $target)

// Single-image document parsing. Returns the document_completed event payload
// (raw_text, markdown, typed pages/blocks, statistics) as value.
Function recognize($imagePath : Text; $modelPath : Text; $tokenizerPath : Text)->$result : Object
	$result:=This._decodeEvents(This._cli.execute(New collection("parse"; "--image"; $imagePath; "--model"; $modelPath; "--tokenizer"; $tokenizerPath)))

// Model compatibility manifest inspection (no inference).
Function inspect($manifestPath : Text)->$result : Object
	$result:=This._cli.execute(New collection("inspect"; "--model-manifest"; $manifestPath))
	If (Not($result.ok))
		Return $result
	End if
	$result:=This._decodeModel($result)

Function version()->$result : Object
	$result:=This._decode(This._cli.execute(New collection("--version")); "version")

Function _decode($result : Object; $field : Text)->$decoded : Object
	var $payload : Variant
	var $previous : Text
	var $parseErrors : Collection
	var CLI_LastErrors : Collection
	If (Not($result.ok))
		return $result
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($result.stdout)
	ON ERR CALL($previous; ek local)
	$parseErrors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If (($parseErrors#Null) | (Value type($payload)#Is object))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a JSON object"; "details"; $parseErrors)
		return $result
	End if
	If ((Value type($payload.protocol)#Is real) & (Value type($payload.protocol)#Is longint))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	If (($payload.protocol#1) | (Value type($payload[$field])#Is text))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	$result.value:=$payload
	$decoded:=$result

// inspect emits a single JSON object {"protocol":1,"model":{...}}.
Function _decodeModel($result : Object)->$decoded : Object
	var $payload : Variant
	var $previous : Text
	var $parseErrors : Collection
	var CLI_LastErrors : Collection
	If (Not($result.ok))
		return $result
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($result.stdout)
	ON ERR CALL($previous; ek local)
	$parseErrors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If (($parseErrors#Null) | (Value type($payload)#Is object) | (Value type($payload.model)#Is object) | ($payload.protocol#1))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a protocol 1 model object"; "details"; $parseErrors)
		return $result
	End if
	$result.value:=$payload.model
	$decoded:=$result

// Processing commands emit a JSONL event stream. The feature value is the
// document_completed event joined with the request_completed status.
Function _decodeEvents($result : Object)->$decoded : Object
	var $events : Collection
	var $line : Text
	var $rest : Text
	var $payload : Variant
	var $previous : Text
	var $parseErrors : Collection
	var CLI_LastErrors : Collection
	var $event : Object
	var $document : Object
	var $request : Object
	If (Not($result.ok))
		return $result
	End if
	$events:=New collection
	$rest:=$result.stdout
	While (Position(Char(10); $rest)>0)
		$line:=Substring($rest; 1; Position(Char(10); $rest)-1)
		$rest:=Substring($rest; Position(Char(10); $rest)+1)
		If ($line#"")
			$previous:=Method called on error(ek local)
			CLI_LastErrors:=Null
			ON ERR CALL("_CaptureError"; ek local)
			$payload:=JSON Parse($line)
			ON ERR CALL($previous; ek local)
			$parseErrors:=CLI_LastErrors
			CLI_LastErrors:=Null
			If (($parseErrors#Null) | (Value type($payload)#Is object) | ($payload.protocol#1))
				$result.ok:=False
				$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI event stream must contain protocol 1 JSON objects"; "details"; $parseErrors)
				return $result
			End if
			$events.push($payload)
		End if
	End while
	If ($rest#"")
		$previous:=Method called on error(ek local)
		CLI_LastErrors:=Null
		ON ERR CALL("_CaptureError"; ek local)
		$payload:=JSON Parse($rest)
		ON ERR CALL($previous; ek local)
		$parseErrors:=CLI_LastErrors
		CLI_LastErrors:=Null
		If (($parseErrors#Null) | (Value type($payload)#Is object) | ($payload.protocol#1))
			$result.ok:=False
			$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI event stream must contain protocol 1 JSON objects"; "details"; $parseErrors)
			return $result
		End if
		$events.push($payload)
	End if
	$document:=Null
	$request:=Null
	For each ($event; $events)
		If ($event.event="document_completed")
			$document:=$event
		End if
		If ($event.event="request_completed")
			$request:=$event
		End if
	End for each
	If (($request=Null) | (Value type($request.status)#Is text))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI event stream lacks request_completed")
		return $result
	End if
	$result.value:=New object("status"; $request.status; "document"; $document; "events"; $events)
	$result.ok:=($request.status="success")
	If (Not($result.ok))
		$result.error:=New object("code"; "inference_error"; "message"; "CLI reported status "+$request.status)
	End if
	$decoded:=$result
