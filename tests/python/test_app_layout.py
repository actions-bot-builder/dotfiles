from pathlib import Path
import sys


APP_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(APP_ROOT / "scripts"))

from app_layout import repository_root_for_app_tree


def test_flattened_checkout_named_apps_stays_inside_checkout(tmp_path):
    checkout = tmp_path / "apps"
    checkout.mkdir()
    (checkout / "AGENTS.md").touch()
    (checkout / "release-components.json").touch()
    # A parent directory may contain unrelated files with familiar names.
    (tmp_path / "plasmoids").mkdir()

    assert repository_root_for_app_tree(checkout) == checkout.resolve()


def test_nested_apps_tree_uses_private_checkout_marker(tmp_path):
    checkout = tmp_path / "dotfiles"
    apps_root = checkout / "apps"
    apps_root.mkdir(parents=True)
    (apps_root / "AGENTS.md").touch()
    (apps_root / "release-components.json").touch()
    guidelines = checkout / ".agents/common/GUIDELINES.md"
    guidelines.parent.mkdir(parents=True)
    guidelines.touch()

    assert repository_root_for_app_tree(apps_root) == checkout.resolve()
