import subprocess
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
COMPLETION = APP_ROOT / "completions/dotfiles-make.bash"


def complete(word: str) -> list[str]:
    result = subprocess.run(
        [
            "bash",
            "--noprofile",
            "--norc",
            "-c",
            'source "$1"; COMP_WORDS=(make build APP =); COMP_CWORD=3; '
            'COMP_LINE="make build $2"; COMP_POINT=${#COMP_LINE}; '
            '_dotfiles_make_complete; printf \'%s\\n\' "${COMPREPLY[@]}"',
            "bash",
            str(COMPLETION),
            word,
        ],
        cwd=APP_ROOT,
        capture_output=True,
        text=True,
        check=True,
    )
    return [line for line in result.stdout.splitlines() if line]


# Bash's default COMP_WORDBREAKS splits words at '='; readline then expects
# COMPREPLY values without the VAR= prefix and keeps it in the command line.
def test_app_completion_uses_manifest_component_ids():
    assert complete("APP=musicp") == ["musicplayer"]


def test_app_completion_lists_components_for_empty_assignment():
    assert "musicplayer" in complete("APP=")


def test_app_completion_includes_version_only_components():
    assert complete("APP=commonui-s") == ["commonui-sdk"]


def test_cpu_completion_lists_supported_profiles():
    assert complete("CPU=amd") == ["amd5700u"]


def test_make_version_rejects_manual_version_override():
    result = subprocess.run(
        [
            "make",
            "--no-print-directory",
            "-s",
            "version",
            "APP=musicplayer",
            "VERSION=v0.0.99999",
        ],
        cwd=APP_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 2
    assert "VERSION cannot be set" in result.stderr
