;; SPDX-License-Identifier: Apache-2.0
;;
;; Sample external app for the hazel WASM PoC. Imported functions are the
;; handle-based hazel ABI (offsets are into this module's linear memory,
;; which the host reads). The host calls on_create(root_handle) to build the
;; page; "on_click" is invoked by the host when the button is tapped.
(module
  (import "hazel" "log"           (func $log (param i32 i32)))
  (import "hazel" "label_create"  (func $label_create (param i32 i32 i32) (result i32)))
  (import "hazel" "row_create"    (func $row_create (param i32 i32) (result i32)))
  (import "hazel" "button_create" (func $button_create (param i32 i32 i32 i32) (result i32)))

  (memory (export "memory") 1)

  ;; string table (fixed offsets; host reads these from module memory)
  (data (i32.const 0)   "wasm\00")
  (data (i32.const 16)  "title\00")
  (data (i32.const 32)  "body\00")
  (data (i32.const 48)  "Hello from WASM\00")
  (data (i32.const 80)  "A\00")
  (data (i32.const 96)  "on_click\00")
  (data (i32.const 112) "INF\00")
  (data (i32.const 128) "wasm app: on_create\00")
  (data (i32.const 160) "wasm button clicked\00")

  ;; on_create(root_handle): build a label + a button whose click handler is
  ;; the module's own "on_click" export (named by offset 96).
  (func (export "on_create") (param $root i32)
    (drop (call $label_create (local.get $root) (i32.const 48) (i32.const 16)))
    (call $log (i32.const 112) (i32.const 128))
    (drop (call $button_create (local.get $root) (i32.const 80) (i32.const 96) (i32.const 0)))
  )

  (func (export "on_click")
    (call $log (i32.const 112) (i32.const 160))
  )
)
