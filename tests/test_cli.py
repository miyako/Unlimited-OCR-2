import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
STARTERS = ROOT / "cli-starters"
ERROR = (
    b'{"protocol":1,"error":{"code":"invalid_arguments","message":'
    b'"expected greet --name <non-empty UTF-8 name> or --version"}}\n'
)


def json_line(value):
    return (json.dumps(value, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


class ContractTests:
    @classmethod
    def setUpClass(cls):
        selected = os.environ.get("TEST_CLI_LANGUAGE")
        if selected not in (None, "none", "go", "rust", "cpp"):
            raise RuntimeError("TEST_CLI_LANGUAGE must be none, go, rust, or cpp")
        if selected == "none":
            raise unittest.SkipTest("CLI toolchains disabled by TEST_CLI_LANGUAGE=none")
        if selected is not None and selected != cls.language:
            raise unittest.SkipTest("TEST_CLI_LANGUAGE selects " + selected)

        config_path = ROOT / "template.json"
        config = json.loads(config_path.read_text(encoding="utf-8")) if config_path.exists() else {}
        initialized = config.get("initialized", False) or (ROOT / "cli").is_dir()
        if initialized:
            configured = config.get("language")
            if configured not in ("go", "rust", "cpp"):
                raise RuntimeError("initialized template.json must configure a CLI language")
            if configured != cls.language:
                if selected is not None:
                    raise RuntimeError(
                        "TEST_CLI_LANGUAGE selects " + selected
                        + " but template.json configures " + configured
                    )
                raise unittest.SkipTest("initialized template selects " + configured)
            original = ROOT / "cli"
            executable_name = config["cli"]
        else:
            original = STARTERS / cls.language
            executable_name = "component-cli"
        if not original.is_dir():
            raise RuntimeError("missing CLI source directory: " + str(original))

        def unavailable(message):
            if selected is not None:
                raise RuntimeError("selected " + cls.language + " toolchain unavailable: " + message)
            raise unittest.SkipTest("unavailable toolchain: " + message)

        missing = [tool for tool in cls.tools if shutil.which(tool) is None]
        if missing:
            unavailable(", ".join(missing))
        compiler = None
        if cls.language == "cpp" and os.name != "nt":
            compiler = next(
                (shutil.which(tool) for tool in ("c++", "g++", "clang++") if shutil.which(tool)),
                None,
            )
            if compiler is None:
                unavailable("C++17 compiler")
        scratch = tempfile.TemporaryDirectory(prefix=".cli-test path ", dir=Path(__file__).parent)
        cls.addClassCleanup(scratch.cleanup)
        root = Path(scratch.name)
        source = root / "source"
        if cls.language == "cpp" and initialized:
            # The C++ CLI builds the vendored engine/ tree via ../engine.
            source.mkdir(parents=True)
            shutil.copytree(original, source / "cli")
            shutil.copytree(
                ROOT / "engine", source / "engine",
                ignore=shutil.ignore_patterns("target", "build", "*.o", "*.a"),
            )
            original = source / "cli"
        else:
            shutil.copytree(original, source)
        environment = os.environ.copy()
        executable_name += ".exe" if os.name == "nt" else ""
        execution_directory = root / "executables with spaces"
        execution_directory.mkdir()
        cls.executable = execution_directory / executable_name
        if cls.language == "go":
            environment.pop("GOOS", None)
            environment.pop("GOARCH", None)
            environment["CGO_ENABLED"] = "0"
            environment.update(
                GOCACHE=str(root / "go-cache"),
                GOPATH=str(root / "go-path"),
                GOTOOLCHAIN="local",
                GOPROXY="off",
                GOSUMDB="off",
            )
            commands = [["go", "build", "-o", str(cls.executable), "."]]
        elif cls.language == "rust":
            environment.pop("CARGO_BUILD_TARGET", None)
            environment["CARGO_TARGET_DIR"] = str(root / "target")
            built_executable = root / "target" / "release" / executable_name
            commands = [["cargo", "build", "--release", "--locked"]]
        else:
            build = root / "build"
            built_executable = build / executable_name
            cmake_source = source / "cli" if (cls.language == "cpp" and initialized) else source
            commands = [
                ["cmake", "-S", str(cmake_source), "-B", str(build),
                 "-DCMAKE_BUILD_TYPE=Release",
                 *([] if os.name == "nt" else ["-DCMAKE_CXX_COMPILER=" + compiler]),
                 *(["-A", "x64"] if os.name == "nt" else [])],
                ["cmake", "--build", str(build), "--config", "Release"],
            ]
        for command in commands:
            # A cold release build can take several minutes on hosted runners.
            result = subprocess.run(
                command, cwd=source, env=environment, capture_output=True, timeout=900
            )
            if result.returncode:
                raise RuntimeError(
                    "build failed: " + repr(command) + "\n"
                    + result.stdout.decode("utf-8", errors="replace")
                    + result.stderr.decode("utf-8", errors="replace")
                )
        if cls.language == "cpp" and not built_executable.exists():
            built_executable = build / "Release" / executable_name
        if cls.language != "go":
            shutil.copy2(built_executable, cls.executable)

    def assert_result(self, arguments, status, stdout, stderr):
        result = subprocess.run(
            [os.fspath(self.executable), *arguments], capture_output=True, timeout=10
        )
        self.assertEqual(result.returncode, status)
        self.assertEqual(result.stdout, stdout)
        self.assertEqual(result.stderr, stderr)

    def test_version(self):
        self.assert_result(["--version"], 0, b'{"protocol":1,"version":"21.0.0"}\n', b"")

    def assert_cli_error(self, arguments, status, code):
        result = subprocess.run(
            [os.fspath(self.executable), *arguments], capture_output=True, timeout=10
        )
        self.assertEqual(result.returncode, status, result.stderr)
        self.assertEqual(result.stdout, b"")
        try:
            payload = json.loads(result.stderr.decode("utf-8"))
        except Exception:
            self.fail("stderr is not a JSON error object: %r" % result.stderr)
        self.assertEqual(payload.get("protocol"), 1)
        self.assertEqual(payload.get("error", {}).get("code"), code)

    def test_help(self):
        result = subprocess.run(
            [os.fspath(self.executable), "--help"], capture_output=True, timeout=10
        )
        self.assertEqual(result.returncode, 0)
        self.assertIn(b"Usage:", result.stdout)
        self.assertEqual(result.stderr, b"")

    def test_invalid_arguments(self):
        cases = [
            [], [""], ["unknown"], ["greet", "--name", "x"],
            ["parse"], ["parse", "--model", "m"], ["parse", "--request"],
            ["parse", "--image", "x.png"],
            ["parse-pages"], ["batch"], ["batch", "--input", "x"],
            ["inspect"], ["--version", "extra"], ["--help", "extra"],
            ["parse", "--model", "m", "--tokenizer", "t", "--image", "i",
             "--profile", "bad"],
            ["parse", "--model", "m", "--tokenizer", "t", "--image", "i",
             "--backend", "tpu"],
            ["parse", "--model", "m", "--tokenizer", "t", "--image", "i",
             "--result-format", "xml"],
            ["parse", "--model", "m", "--tokenizer", "t", "--image", "i",
             "--model", "n"],
        ]
        for arguments in cases:
            with self.subTest(arguments=arguments):
                self.assert_cli_error(arguments, 1, "invalid_arguments")

    def test_missing_model_resources(self):
        # Tokenizer resolution happens before model load; a nonexistent
        # tokenizer must fail with TOKENIZER_ERROR after request events.
        result = subprocess.run(
            [os.fspath(self.executable), "parse",
             "--model", "/nonexistent/model.uocr",
             "--tokenizer", "/nonexistent/tokenizer",
             "--image", "x.png"],
            capture_output=True, timeout=30,
        )
        self.assertEqual(result.returncode, 4, result.stdout + result.stderr)
        events = [
            json.loads(line)
            for line in result.stdout.decode("utf-8").splitlines() if line.strip()
        ]
        self.assertTrue(events)
        self.assertEqual(events[0].get("event"), "request_started")
        self.assertEqual(events[-1].get("event"), "request_completed")
        self.assertEqual(events[-1].get("status"), "failed")
        codes = [e.get("error", {}).get("code") for e in events if e.get("event") == "error"]
        self.assertIn("TOKENIZER_ERROR", codes)

class GoCLI(ContractTests, unittest.TestCase):
    language = "go"
    tools = ("go",)


class RustCLI(ContractTests, unittest.TestCase):
    language = "rust"
    tools = ("cargo", "rustc")


class CppCLI(ContractTests, unittest.TestCase):
    language = "cpp"
    tools = ("cmake",)


if __name__ == "__main__":
    unittest.main()
