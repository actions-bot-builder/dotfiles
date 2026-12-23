from PySide6.QtWidgets import QGroupBox, QVBoxLayout, QWidget


def section(title: str, body: QWidget) -> QGroupBox:
    """A titled group holding one widget, laid out like the C++ gallery's.

    The margins and spacing are Qt's own: a group box with hand-set margins is
    a few pixels taller than the same box in the C++ debugger.
    """
    box = QGroupBox(title)
    layout = QVBoxLayout(box)
    layout.addWidget(body)
    return box
