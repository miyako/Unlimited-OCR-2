//%attributes = {"invisible":true}
var $ignored : Integer
var $parameter; $name; $target : Text
var $folderPath : Text
var $request; $result; $report; $manifestObj : Object
var $tool : cs.UnlimitedOCR2.OCR
var $requestFile; $statusFile : 4D.File
var $renamedExecutable : 4D.File
var $manifestFile : 4D.File
var $manifestFolder : 4D.Folder
var $tokenizerDir : 4D.Folder
var $cases : Collection
var $invalid : Variant
var HOST_StatusFile : 4D.File
var HOST_Phase : Text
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
HOST_Phase:="constructor"
HOST_PreviousHandler:=Method called on error(ek local)
ON ERR CALL("Host_error"; ek local)
$target:="macOS-universal"
If (Is Windows)
	$target:="Windows-x64"
End if
$tool:=cs.UnlimitedOCR2.OCR.new($target)
$cases:=New collection("version")
$report:=New object("success"; True; "finished"; False; "cases"; New collection)
$report.compiled:=$tool._cli.compiled
HOST_Phase:="renamed executable"
If (Is Windows)
	$renamedExecutable:=File($request.executable; fk platform path)
Else
	$renamedExecutable:=File($request.executable; fk posix path)
End if
$report.renamedExecutable:=cs.UnlimitedOCR2._Process.new().execute($renamedExecutable; New collection("--version"))
If (Not($report.renamedExecutable.ok))
	$report.success:=False
End if
HOST_Phase:="feature cases"
If ($request.expectCompiled#$report.compiled)
	$report.success:=False
End if
For each ($name; $cases)
	$result:=$tool.version()
	$report.cases.push($result)
	If (Not($result.ok))
		$report.success:=False
	Else
		If ($result.value.version#"21.0.0")
			$report.success:=False
		End if
	End if
End for each
$result:=$tool.version()
$report.version:=$result
If (Not($result.ok))
	$report.success:=False
Else
	If ($result.value.version#"21.0.0")
		$report.success:=False
	End if
End if
HOST_Phase:="invalid recognize"
$result:=$tool.recognize(""; "/nonexistent/model.uocr"; "/nonexistent/tokenizer")
$report.invalid:=$result
If ($result.ok | ($result.exitCode#1))
	$report.success:=False
End if
HOST_Phase:="manifest fixture"
$tokenizerDir:=$requestFile.parent.folder("fixtures").folder("tokenizer")
// The manifest only needs existing files; the tokenizer entry requires a
// tokenizer.json inside the directory, content is irrelevant for inspect.
$manifestFile:=$requestFile.parent.file("manifest-fixture.json")
$manifestObj:=New object("schema"; 1; "id"; "unlimited-ocr-v1-fixture"; "model_version"; "1"; "family"; "unlimited-ocr"; "quantization"; New object("format"; "fp16"); "files"; New object("weights"; New object("path"; $requestFile.path); "tokenizer"; New object("directory"; $tokenizerDir.path)))
$manifestFile.setText(JSON Stringify($manifestObj))
$result:=$tool.inspect($manifestFile.path)
$report.inspect:=$result
If (Not($result.ok))
	$report.success:=False
Else
	If ($result.value.id#"unlimited-ocr-v1-fixture")
		$report.success:=False
	End if
End if
HOST_Phase:="missing model resources"
$result:=$tool.recognize("/nonexistent/page.png"; "/nonexistent/model.uocr"; "/nonexistent/tokenizer")
$report.missingModel:=$result
If ($result.ok | ($result.exitCode#4))
	$report.success:=False
End if
$result:=$tool._decodeEvents(New object("ok"; True; "stdout"; "not json\n"; "stderr"; ""; "exitCode"; 0))
$report.eventsInvalid:=$result
If ($result.ok | ($result.error.code#"invalid_protocol"))
	$report.success:=False
End if
HOST_Phase:="missing executable"
$result:=cs.UnlimitedOCR2._CLI.new("missing-cli"; $target).execute(New collection("--version"))
$report.missing:=$result
If ($result.error.code#"missing_executable")
	$report.success:=False
End if
$result:=cs.UnlimitedOCR2.OCR.new("unsupported-arm-target").version()
$report.unsupported:=$result
If ($result.error.code#"unsupported_architecture")
	$report.success:=False
End if
HOST_Phase:="launch failure"
$result:=cs.UnlimitedOCR2._Process.new().execute($requestFile; New collection)
$report.launch:=$result
If ($result.error.code#"launch_failed")
	$report.success:=False
End if
HOST_Phase:="malformed protocol"
$result:=$tool._decode(New object("ok"; True; "stdout"; "not json"; "stderr"; ""; "exitCode"; 0); "version")
$report.protocol:=$result
If ($result.error.code#"invalid_protocol")
	$report.success:=False
End if
$report.protocolTypes:=New collection
For each ($name; New collection("{\"protocol\":true,\"version\":\"invalid\"}"; "{\"protocol\":false,\"version\":\"invalid\"}"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "version")
	$report.protocolTypes.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":null,\"version\":\"invalid\"}"; "stderr"; ""; "exitCode"; 0); "version")
$report.protocolNull:=$result
If ($result.ok | ($result.error.code#"invalid_protocol"))
	$report.success:=False
End if
$report.protocolScalars:=New collection
For each ($name; New collection("true"; "false"; "null"; "1"; "[]"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "version")
	$report.protocolScalars.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
HOST_Phase:="File argument"
$result:=cs.UnlimitedOCR2._CLI.new("unlimitedocr2"; $target).execute(New collection("inspect"; "--model-manifest"; $manifestFile))
$report.fileArgument:=$result
If (Not($result.ok))
	$report.success:=False
End if
$report.rejectedArguments:=New collection
HOST_Phase:="scalar arguments"
For each ($invalid; New collection(123; 1.25; True; False; Null; Current date; Current time; New collection; New object))
	$result:=cs.UnlimitedOCR2._Process.new().execute($requestFile; New collection($invalid))
	$report.rejectedArguments.push(New object("type"; Value type($invalid); "result"; $result))
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.rejectedNul:=New collection
HOST_Phase:="NUL arguments"
For each ($name; New collection(Char(0)+"prefix"; "middle"+Char(0)+"suffix"; "trailing"+Char(0)))
	$result:=cs.UnlimitedOCR2._Process.new().execute($requestFile; New collection($name))
	$report.rejectedNul.push($result)
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.missingFile:=cs.UnlimitedOCR2._Process.new().execute(Null; New collection)
$report.missingArguments:=cs.UnlimitedOCR2._Process.new().execute($requestFile; Null)
If ($report.missingFile.ok | ($report.missingFile.error.code#"invalid_argument"))
	$report.success:=False
End if
If ($report.missingArguments.ok | ($report.missingArguments.error.code#"invalid_argument"))
	$report.success:=False
End if
HOST_Phase:="Folder argument"
$manifestFolder:=$manifestFile.parent
$result:=cs.UnlimitedOCR2._CLI.new("unlimitedocr2"; $target).execute(New collection("inspect"; "--model-manifest"; $manifestFolder))
$report.folderArgument:=$result
If ($result.ok)
	$report.success:=False
End if
$report.finished:=True
ON ERR CALL(HOST_PreviousHandler; ek local)
$statusFile.setText(JSON Stringify($report))
HOST_StatusFile:=Null
HOST_Phase:=""
HOST_PreviousHandler:=""
QUIT 4D
