import importlib.util
from pathlib import Path
import urllib.error
import urllib.parse
import urllib.request

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "mymedia/tests/api_sanity_checks.py"
SPEC = importlib.util.spec_from_file_location("api_sanity_checks", SCRIPT)
api_sanity = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(api_sanity)


def test_omdb_sanity_uses_the_environment_key_and_redacts_request_errors(
    monkeypatch, capsys
):
    synthetic_key = "synthetic-test-api-key"
    url = api_sanity.omdb_request_url(synthetic_key)
    query = urllib.parse.parse_qs(urllib.parse.urlsplit(url).query)

    assert query == {"i": ["tt3896198"], "apikey": [synthetic_key]}

    def fail_with_request_url(request, timeout):
        raise urllib.error.URLError(request.full_url)

    monkeypatch.setattr(urllib.request, "urlopen", fail_with_request_url)
    with pytest.raises(SystemExit):
        api_sanity.fetch_json(
            url,
            "test-agent",
            error_url="https://www.omdbapi.com/",
            redact_error=True,
        )

    output = capsys.readouterr().out
    assert "https://www.omdbapi.com/" in output
    assert synthetic_key not in output
