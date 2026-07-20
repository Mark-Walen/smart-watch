"""hazel.dsl - SwiftUI-like DSL (Python host) for Hazel UI pages.

Imported by ``.page.py`` files::

    from hazel.dsl import Page, Label, Button, Row, bind

The generator (scripts/hazel_ui_gen.py) instantiates ``Page`` subclasses,
calls ``body()``, and emits C against the Hazel runtime. Python is the
*interim* authoring frontend; the semantic model (page tree, styles, bind
paths) is the stable contract - see ui-framework-v1.1.md section 7.
"""

# ---- bind path proxy -------------------------------------------------------
# ``bind.playback.current_track.title`` records the field path as a string.
# The generator turns it into a hazel_bind_* call wired to that C field.
class _Bind:
    __slots__ = ("path",)

    def __init__(self, path=""):
        self.path = path

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return _Bind((self.path + "." if self.path else "") + name)

    def __repr__(self):
        return "bind." + self.path


bind = _Bind()


# ---- builder context -------------------------------------------------------
# While a Page.body() runs, widget constructors append nodes to the current
# container; ``with Row(...):`` pushes a new child list.
class _Builder:
    def __init__(self):
        self.children = []
        self.stack = [self.children]


_current = None


def _add(node):
    if _current is not None:
        _current.stack[-1].append(node)


def _begin():
    global _current
    _current = _Builder()


def _end():
    global _current
    b = _current
    _current = None
    return b.children


# ---- widget IR node --------------------------------------------------------
class Widget:
    """A node in the page tree: a widget type + props + children."""

    def __init__(self, type, **props):
        self.type = type
        self.props = props
        self.children = []
        _add(self)

    def __enter__(self):
        if _current is not None:
            _current.stack.append(self.children)
        return self

    def __exit__(self, *exc):
        if _current is not None:
            _current.stack.pop()
        return False


# ---- widget constructors ---------------------------------------------------
def Label(text=None, style=None, align=None, **kw):
    return Widget("Label", text=text, style=style, align=align, **kw)


def Button(icon=None, on_click=None, visible=None, hidden=None, style=None, align=None, **kw):
    return Widget("Button", icon=icon, on_click=on_click, visible=visible,
                  hidden=hidden, style=style, align=align, **kw)


def Row(style=None, align=None, **kw):
    return Widget("Row", style=style, align=align, **kw)


def Col(style=None, align=None, **kw):
    return Widget("Col", style=style, align=align, **kw)


def Stack(style=None, align=None, **kw):
    return Widget("Stack", style=style, align=align, **kw)


def Image(src=None, size=None, style=None, align=None, **kw):
    return Widget("Image", src=src, size=size, style=style, align=align, **kw)


# ---- base classes ----------------------------------------------------------
class Page:
    """A page. Subclass and set ``state`` + override ``body()``."""

    state = []  # list of (name, c_type)

    def body(self):
        pass

    def _build(self):
        _begin()
        try:
            self.body()
        finally:
            ir = _end()
        return ir


class Component:
    """A reusable, parametric view. Subclass and set ``props`` + ``body()``."""

    props = []  # list of (name, c_type)

    def body(self):
        pass

    def _build(self):
        _begin()
        try:
            self.body()
        finally:
            ir = _end()
        return ir


# ---- styles ----------------------------------------------------------------
class Style:
    """A named property bundle. ``base=`` inherits from another style."""

    def __init__(self, base=None, **props):
        self.base = base
        self.props = props


class Stylesheet(dict):
    """A named dict of styles: ``styles["album"] = Style(...)``."""

    def __init__(self, name, *a, **kw):
        super().__init__(*a, **kw)
        self.name = name
