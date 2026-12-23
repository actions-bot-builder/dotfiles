"""Run Shiboken's stub generator for the compiled CommonQt module."""

import PySide6
import shiboken6  # noqa: F401 - loads Shiboken's embedded signature support
from shibokensupport.signature.lib import pyi_generator

# Shiboken 6.12's external-module CLI path skips this import, then its import
# postprocessor reads the missing global. The in-tree PySide path sets it.
pyi_generator.PySide6 = PySide6
pyi_generator.main()
