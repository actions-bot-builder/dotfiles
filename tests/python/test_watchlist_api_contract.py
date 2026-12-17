import re
import subprocess
from pathlib import Path

import yaml

APP_ROOT = Path(__file__).resolve().parents[2]
SPEC_PATH = APP_ROOT / "watchlistd/openapi.yaml"
CONTRACT_REVISION_SCRIPT = APP_ROOT / "scripts/contract-revision.sh"
CONTRACT_REVISION_FILE = APP_ROOT / "watchlistd/contract.revision"
GENERATED_API = APP_ROOT / "mymedia/src/gen/client/OAIDefaultApi.h"
GENERATED_CLIENT_DIR = APP_ROOT / "mymedia/src/gen/client"
OPENAPI_GENERATOR_SCRIPT = APP_ROOT / "scripts/generate-openapi-client.sh"
CLIENT_DIR = APP_ROOT / "mymedia/src/watchlist"
SOURCE_DIR = APP_ROOT / "mymedia/src"

# The AniList lookups the app makes. The daemon owns the AniList client, so
# these must arrive as generated OpenAPI operations, never as direct GraphQL.
APP_ANILIST_OPERATIONS = [
    "SearchReading",
    "GetAnimeRecommendations",
    "GetWatchOrder",
]


def load_spec():
    with open(SPEC_PATH, "r", encoding="utf-8") as f:
        return yaml.safe_load(f)


def load_operation_ids(spec):
    operations = []
    for path, methods in spec.get("paths", {}).items():
        for method, operation in methods.items():
            if method in {"parameters", "$ref"} or not isinstance(operation, dict):
                continue
            operation_id = operation.get("operationId")
            if operation_id:
                operations.append((path, method, operation_id))
    return operations


def lower_camel(name):
    return name[0].lower() + name[1:]


def test_every_operation_has_a_generated_signal():
    generated = GENERATED_API.read_text(encoding="utf-8")
    missing = [
        operation_id
        for _, _, operation_id in load_operation_ids(load_spec())
        if f"{lower_camel(operation_id)}SignalFull(" not in generated
    ]
    assert not missing, f"Operations missing from the generated client: {missing}"


def test_published_contract_revision_is_current():
    # A stale file either blocks every machine or lets a stale pair rewrite
    # shared files.
    result = subprocess.run(
        ["bash", str(CONTRACT_REVISION_SCRIPT)],
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 0, (
        f"Contract revision script failed with exit code {result.returncode}\n"
        f"stdout:\n{result.stdout}\n"
        f"stderr:\n{result.stderr}"
    )

    digest = result.stdout.strip()
    assert re.fullmatch(r"(sha256:[0-9a-f]{64}|cksum:\d+:\d+)", digest), (
        f"contract-revision.sh printed an unexpected digest: {digest!r}"
    )
    assert CONTRACT_REVISION_FILE.exists(), (
        "contract.revision is missing; run scripts/contract-revision.sh --write"
    )
    stored = CONTRACT_REVISION_FILE.read_text(encoding="utf-8").strip()
    assert stored == digest, (
        "contract.revision is stale; run scripts/contract-revision.sh --write "
        "and commit the result"
    )


def test_generated_client_postprocessing_is_applied_and_invalidates_cache():
    cmake = (GENERATED_CLIENT_DIR / "CMakeLists.txt").read_text(encoding="utf-8")
    minimum = re.search(r"(?m)^cmake_minimum_required\(VERSION ([0-9.]+)\)$", cmake)
    assert minimum, "Generated Qt client has no CMake minimum declaration"
    assert tuple(map(int, minimum.group(1).split("."))) >= (3, 16), (
        f"Generated Qt client requires obsolete CMake {minimum.group(1)}"
    )

    media_model = (GENERATED_CLIENT_DIR / "OAIMediaItem.h").read_text(encoding="utf-8")
    assert re.search(r"\bbool\s+m_is_ignored\s*=\s*false;", media_model), (
        "Generated OAIMediaItem leaves is_ignored indeterminate"
    )

    scalar_member = re.compile(
        r"(?m)^[ \t]*(?:bool|(?:q?u?int(?:8|16|32|64)(?:_t)?|size_t|int|long|double|float))"
        r"[ \t]+(?P<member>m_[A-Za-z0-9_]+);[ \t]*$"
    )
    uninitialized = []
    for header in sorted(GENERATED_CLIENT_DIR.glob("OAI*.h")):
        uninitialized.extend(
            f"{header.name}:{match.group('member')}"
            for match in scalar_member.finditer(header.read_text(encoding="utf-8"))
        )
    assert not uninitialized, f"Uninitialized generated scalar members: {uninitialized}"

    helpers = (GENERATED_CLIENT_DIR / "OAIHelpers.cpp").read_text(encoding="utf-8")
    assert "Qt::DateFormat formatEnum = Qt::ISODate;" in helpers

    generator_script = OPENAPI_GENERATOR_SCRIPT.read_text(encoding="utf-8")
    assert (
        'POSTPROCESSOR="$SCRIPT_DIR/postprocess_openapi_client.py"' in generator_script
    )
    hash_line = next(
        line
        for line in generator_script.splitlines()
        if line.startswith("CURRENT_HASH=")
    )
    assert "$POSTPROCESSOR" in hash_line, (
        "Changing the post-processor would not invalidate the generated-client cache"
    )


def test_both_readers_point_at_the_published_revision():
    # A typo fails open: the fetch 404s and the check silently disappears.
    published = "watchlistd/contract.revision"
    assert (APP_ROOT / published).is_file()
    sources = {
        "mymedia": (APP_ROOT / "mymedia/src/core/contractgate.h").read_text(
            encoding="utf-8"
        ),
        "watchlistd": (
            APP_ROOT / "watchlistd/internal/version/contract.go"
        ).read_text(encoding="utf-8"),
    }
    missing = [name for name, source in sources.items() if published not in source]
    assert not missing, f"{missing} no longer read the published contract revision"


def test_the_daemon_gates_startup_on_the_contract_revision():
    # The writer must never start when the contract check refuses.
    main = (APP_ROOT / "watchlistd/cmd/watchlistd/main.go").read_text(
        encoding="utf-8"
    )
    assert "VerifyWatchlistContract(" in main, "watchlistd does not verify its contract"
    assert main.index("VerifyWatchlistContract(") < main.index("NewDaemon(")


def test_mymedia_checks_the_contract_before_shared_state():
    main = (APP_ROOT / "mymedia/src/core/main.cpp").read_text(encoding="utf-8")
    assert "ContractGate::checkStartup" in main, (
        "mymedia no longer checks the published contract revision at startup"
    )
    assert main.index("checkStartup") < main.index("runSingleInstanceApp"), (
        "the contract gate runs after the single-instance socket is opened"
    )


def test_anilist_calls_use_the_generated_client():
    # The watchlist client is split across several translation units.
    client = "\n".join(
        path.read_text(encoding="utf-8") for path in sorted(CLIENT_DIR.glob("*.cpp"))
    )
    missing = [
        operation_id
        for operation_id in APP_ANILIST_OPERATIONS
        if f"{lower_camel(operation_id)}SignalFull" not in client
    ]
    assert not missing, f"AniList operations bypass WatchlistApiCall: {missing}"


def test_mymedia_does_not_call_anilist_directly():
    offenders = []
    for path in SOURCE_DIR.rglob("*"):
        if not path.is_file() or path.suffix not in {".cpp", ".h"}:
            continue
        if "src/gen" in path.as_posix():
            continue
        content = path.read_text(encoding="utf-8", errors="ignore")
        if re.search(r"graphql\.anilist\.co|anilist\.co/graphql", content):
            offenders.append(path.relative_to(APP_ROOT).as_posix())
    assert not offenders, f"Direct AniList GraphQL endpoint left in: {offenders}"
