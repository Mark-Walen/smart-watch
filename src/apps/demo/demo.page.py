# DSL demo page.
#
# The same screen as the Step 1 hand-written demo (title + body + a row of
# two buttons), now declared in the Hazel DSL and generated to C by
# hazel_ui_gen.py -> generated/demo.c. The app delegate (demo_app.c) calls
# hazel_demo_page_create(app->root) from on_create.

from hazel.dsl import Page, Label, Button, Row


class DemoPage(Page):
    state = []  # static page; no bindings in this slice

    def body(self):
        Label("Hazel", style="title", align=("top_mid", 0, 40))
        Label("Hello, watch", style="body", align=("center", 0, 0))
        with Row(align=("bottom_mid", 0, -40)):
            Button(icon="A", on_click="demo_btn_click")
            Button(icon="B", on_click="demo_btn_click")
