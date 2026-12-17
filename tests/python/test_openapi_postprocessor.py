import importlib.util
from pathlib import Path

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/postprocess_openapi_client.py"
SPEC = importlib.util.spec_from_file_location("postprocess_openapi_client", SCRIPT)
assert SPEC and SPEC.loader
postprocessor = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(postprocessor)


def write_client(client_dir: Path, *, newline: str = "\n") -> None:
    client_dir.mkdir(parents=True)
    (client_dir / "CMakeLists.txt").write_text(
        f"cmake_minimum_required(VERSION 3.5){newline}", encoding="utf-8"
    )
    (client_dir / "OAIMediaItem.h").write_text(
        newline.join(
            [
                "class OAIMediaItem {",
                "    bool m_is_ignored;",
                "    qint64 m_progress;",
                "    quint32 m_total_units;",
                "    int m_rank;",
                "    double m_score;",
                "    QString m_title;",
                "};",
                "",
            ]
        ),
        encoding="utf-8",
        newline="",
    )
    (client_dir / "OAIHelpers.cpp").write_text(
        newline.join(
            [
                "struct CustomDateTimeFormat {",
                "    Qt::DateFormat formatEnum;",
                "};",
                "",
            ]
        ),
        encoding="utf-8",
        newline="",
    )


def test_postprocesses_generated_scalar_and_date_defaults(tmp_path):
    client = tmp_path / "client"
    write_client(client)

    changed = postprocessor.postprocess_client(client)

    assert changed == 3
    assert "cmake_minimum_required(VERSION 3.16)" in (client / "CMakeLists.txt").read_text()
    model = (client / "OAIMediaItem.h").read_text()
    assert "bool m_is_ignored = false;" in model
    for declaration in (
        "qint64 m_progress = 0;",
        "quint32 m_total_units = 0;",
        "int m_rank = 0;",
        "double m_score = 0;",
    ):
        assert declaration in model
    assert "QString m_title;" in model
    assert "Qt::DateFormat formatEnum = Qt::ISODate;" in (client / "OAIHelpers.cpp").read_text()


def test_postprocessing_is_idempotent(tmp_path):
    client = tmp_path / "client"
    write_client(client)

    postprocessor.postprocess_client(client)
    assert postprocessor.postprocess_client(client) == 0


def test_removes_trailing_whitespace_from_generated_api_source(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    source = client / "OAIDefaultApi.cpp"
    source.write_text("void f() {  \n\t\n}\n", encoding="utf-8")

    postprocessor.postprocess_client(client)

    assert source.read_text(encoding="utf-8") == "void f() {\n\n}\n"


def test_preserves_newer_cmake_minimum(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    (client / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.22)\n", encoding="utf-8"
    )

    postprocessor.postprocess_client(client)

    assert (client / "CMakeLists.txt").read_text() == "cmake_minimum_required(VERSION 3.22)\n"


def test_preserves_crlf_line_endings(tmp_path):
    client = tmp_path / "client"
    write_client(client, newline="\r\n")

    postprocessor.postprocess_client(client)

    for path in client.iterdir():
        content = path.read_bytes()
        assert b"\r\n" in content
        assert b"\n" not in content.replace(b"\r\n", b"")


def test_fails_when_required_generated_shape_changes(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    (client / "OAIHelpers.cpp").write_text("// changed generator output\n", encoding="utf-8")

    with pytest.raises(postprocessor.PostprocessError, match="formatEnum declaration"):
        postprocessor.postprocess_client(client)


def test_reports_missing_generated_files(tmp_path):
    with pytest.raises(postprocessor.PostprocessError, match="Required generated file"):
        postprocessor.postprocess_client(tmp_path / "missing")


def write_container_model(client_dir: Path, *, body: str | None = None) -> None:
    """A request model with a list field, shaped like the Qt generator's output."""
    (client_dir / "OAIPatchItemInput.h").write_text(
        "\n".join(
            [
                "class OAIPatchItemInput {",
                "    QString m_operation_id;",
                "    bool m_operation_id_isSet = false;",
                "    QList<QString> m_tags;",
                "    bool m_tags_isSet = false;",
                "};",
                "",
            ]
        ),
        encoding="utf-8",
        newline="",
    )
    insert = body or '        obj.insert(QString("tags"), ::OpenAPI::toJsonValue(m_tags));'
    (client_dir / "OAIPatchItemInput.cpp").write_text(
        "\n".join(
            [
                "QString OAIPatchItemInput::asJson() const {",
                "    QJsonObject obj = this->asJsonObject();",
                "    return QString(bytes);",
                "}",
                "",
                "QJsonObject OAIPatchItemInput::asJsonObject() const {",
                "    QJsonObject obj;",
                "    if (m_operation_id_isSet) {",
                '        obj.insert(QString("operation_id"), ::OpenAPI::toJsonValue(m_operation_id));',
                "    }",
                "    if (m_tags.size() > 0) {",
                insert,
                "    }",
                "    return obj;",
                "}",
                "",
                "bool OAIPatchItemInput::isSet() const {",
                "    bool isObjectUpdated = false;",
                "    do {",
                "        if (m_tags.size() > 0) {",
                "            isObjectUpdated = true;",
                "            break;",
                "        }",
                "    } while (false);",
                "    return isObjectUpdated;",
                "}",
                "",
            ]
        ),
        encoding="utf-8",
        newline="",
    )


def test_empty_container_is_serialized_when_explicitly_set(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    write_container_model(client)

    postprocessor.postprocess_client(client)

    generated = (client / "OAIPatchItemInput.cpp").read_text()
    json_body = generated.split("QJsonObject OAIPatchItemInput::asJsonObject", 1)[1]
    json_body = json_body.split("bool OAIPatchItemInput::isSet", 1)[0]
    assert "if (m_tags_isSet) {" in json_body
    assert 'obj.insert(QString("tags"), ::OpenAPI::toJsonValue(m_tags));' in json_body
    assert "m_tags.size() > 0" not in json_body
    # The isSet() probe keeps the cheaper emptiness test: it only reports whether
    # the object carries a change, not whether the body must spell one out.
    assert "if (m_tags.size() > 0) {" in generated.split("bool OAIPatchItemInput::isSet", 1)[1]


def test_container_guard_drift_fails_loudly(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    write_container_model(client, body="        // the generator stopped inserting the container")

    with pytest.raises(postprocessor.PostprocessError, match="unexpected body"):
        postprocessor.postprocess_client(client)


def test_container_member_without_set_flag_fails_loudly(tmp_path):
    client = tmp_path / "client"
    write_client(client)
    write_container_model(client)
    header = client / "OAIPatchItemInput.h"
    header.write_text(
        header.read_text().replace("bool m_tags_isSet = false;", ""), encoding="utf-8"
    )

    with pytest.raises(postprocessor.PostprocessError, match="m_tags_isSet is missing"):
        postprocessor.postprocess_client(client)
