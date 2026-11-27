import subprocess
import tempfile
from pathlib import Path

CRG = Path(__file__).resolve().parents[1] / "crg"


def run(*args, input=None):
    return subprocess.run([str(CRG), *args], input=input, text=True,
                          capture_output=True)


def test_literals_and_repetition():
    r = run("fo+", input="foo\nf\nxfoo\n")
    assert r.returncode == 0
    assert r.stdout == "foo\nxfoo\n"


def test_alternation_and_case():
    r = run("-i", "cat|dog", input="CAT\ndog\nbird\n")
    assert r.returncode == 0
    assert r.stdout == "CAT\ndog\n"


def test_character_class_and_escape():
    r = run("[A-Z]+[0-9]?", input="ABC12\nabc\nQ7\n")
    assert r.returncode == 0
    assert r.stdout == "ABC12\nQ7\n"


def test_invert_and_count():
    r = run("-v", "^x", input="xone\nyes\nx\n")
    assert r.returncode == 0
    assert r.stdout == "yes\n"
    r = run("-c", "o+", input="one\noo\nno match\n")
    assert r.returncode == 0
    assert r.stdout == "2\n"


def test_group_and_dot():
    r = run("(ab)+c", input="abc\nzz\nababc\n")
    assert r.returncode == 0
    assert r.stdout == "abc\nababc\n"


def test_invalid_pattern():
    r = run("[", input="text\n")
    assert r.returncode == 2
    assert "invalid pattern" in r.stderr


if __name__ == "__main__":
    for name, value in sorted(globals().items()):
        if name.startswith("test_"):
            value()
            print("ok " + name)
