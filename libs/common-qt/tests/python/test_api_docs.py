import importlib.util
from pathlib import Path

COMMON_QT_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = COMMON_QT_ROOT / "scripts/gen_api_docs.py"
SPEC = importlib.util.spec_from_file_location("commonqt_api_docs", SCRIPT)
assert SPEC and SPEC.loader
generator = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(generator)


def test_keeps_braced_default_arguments_and_member_initializers():
    source = """
struct Options {
  QString displayText = {};
  QColor textColor = {};
  void configure(const Options &options = {});
};
"""

    interface = generator.clean_interface(source)

    assert "QString displayText={};" in interface
    assert "QColor textColor={};" in interface
    assert "void configure(const Options &options={});" in interface
    assert "displayText=;;" not in interface
