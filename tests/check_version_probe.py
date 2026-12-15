"""Exercise the libgretl version-query protocols without Matplotlib."""

import subprocess
import sys
import tempfile
from pathlib import Path


EXPR = 'set print "-"; print sprintf("%.1f.%s", GPVAL_VERSION, GPVAL_PATCHLEVEL)'
VERSION = b"5.4.0\n"


def main():
    exe = str(Path(sys.argv[1]).resolve())
    mode, project_version = sys.argv[2:4]
    with tempfile.TemporaryDirectory(prefix="gpver probe ") as tmp:
        cwd = Path(tmp)

        def run(*args):
            return subprocess.run([exe, *args], cwd=cwd, capture_output=True,
                                  timeout=15)

        if mode in ("legacy", "windows"):
            suffix = "12345" if mode == "windows" else ""
            query = cwd / ("gpver_query" + suffix)
            answer = cwd / ("gpver" + suffix + ".txt")
            variable = "GPVER" if suffix else "gpver"
            query.write_text(
                f'{variable} = sprintf("%.1f.%s", GPVAL_VERSION, GPVAL_PATCHLEVEL)\n'
                f'set print "{answer.as_posix()}"\n'
                f'print {variable}\n', encoding="utf-8"
            )
            result = run(str(query))
            assert result.returncode == 0, result.stderr
            assert result.stdout == b"", result.stdout
            assert result.stderr == b"", result.stderr
            assert answer.read_bytes() == VERSION
            assert set(cwd.iterdir()) == {query, answer}
        elif mode == "stdout":
            result = run("-e", EXPR)
            assert result.returncode == 0, result.stderr
            assert result.stdout.replace(b"\r\n", b"\n") == VERSION, result.stdout
            assert result.stderr == b"", result.stderr
            assert not list(cwd.iterdir())
        elif mode == "invalid":
            for args in [("-e",), ("-e", "plot sin(x)")]:
                result = run(*args)
                assert result.returncode != 0, args
                assert result.stdout == b"", result.stdout
                assert result.stderr, args
            assert not list(cwd.iterdir())
        elif mode == "cli-version":
            result = run("--version")
            assert result.returncode == 0, result.stderr
            assert result.stdout.decode().splitlines() == [f"gp-executor {project_version}"]
            assert result.stderr == b"", result.stderr
            assert not list(cwd.iterdir())
        else:
            raise ValueError(mode)


if __name__ == "__main__":
    main()
