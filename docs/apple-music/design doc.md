Here's the Apple Watch / watchOS Apple Music design language as a structured spec a code agent can directly implement:

watchOS Apple Music — Design Language Spec
Canvas
screen: 240 × 284px
background: #000000
corner-radius: 51px (screen bezel)
font-stack: -apple-system, "SF Pro Rounded", "SF Pro Display", system-ui, sans-serif
font-smoothing: antialiased
Color Tokens
--am-red:          #fc3c44   /* Apple Music brand, progress fill, active state */
--text-primary:    #ffffff
--text-secondary:  rgba(255,255,255,0.50)
--text-tertiary:   rgba(255,255,255,0.35)
--separator:       rgba(255,255,255,0.07)   /* 1px horizontal rules */
--surface-overlay: rgba(255,255,255,0.06)   /* active/selected row tint */
--icon-btn-bg:     rgba(0,0,0,0.40)        /* frosted icon button */
--scrubber-track:  rgba(255,255,255,0.12)
--playback-circle: rgba(255,255,255,0.12)  /* frosted play/pause button bg */
Typography Scale
large-title:   17px / weight 700 / tracking -0.4px   → screen headers ("Library", "Up Next")
title:         15px / weight 600 / tracking -0.3px   → song title
body:          13px / weight 500 / tracking -0.2px   → list row primary label
caption:       12px / weight 400 / tracking 0        → artist name
micro:         10.5px / weight 400                   → list row subtext, AirPlay label
timestamp:     9px / weight 500                      → progress bar time stamps
Now Playing Screen Layout
┌─────────────────────────┐  y=0
│   [≡]           [queue] │  overlay icons at y=10, x=12 / x=200
│                         │
│      ALBUM ART          │  full-width, height=148px
│      (object-fit:cover) │  bg = album dominant color (fallback)
│                         │
│  ░░░░ fade-to-black ░░░ │  gradient: transparent → #000, bottom 56px of art
└─────────────────────────┘  y=148

y=155  SONG TITLE (title token)          [♥ heart icon 19×19]
y=170  Artist name (caption token)

y=182  ████░░░░░░░░░░░░ scrubber          height=3px, fill=#fc3c44, track=rgba(255,255,255,0.12)
y=187  0:42                        −2:38  timestamp token, text-tertiary

y=200  [⏮ 28px]   [⏯ circle 50px]   [⏭ 28px]   centered row, justify-between, px=20
                    frosted glass circle, radius=50%

y=260  AirPlay icon + "iPhone" label     centered, text-tertiary, icon 16×16
Component Specs
Album Art Block

width: 100% (240px)
height: 148px
object-fit: cover
background-color: <track dominant hex>   /* shown while image loads */
bottom-gradient: linear-gradient(to bottom, transparent 0%, #000 100%), height 56px, absolute
Scrubber / Progress Bar

height: 3px
border-radius: 2px
track-color: rgba(255,255,255,0.12)
fill-color: #fc3c44
fill-transition: width 0.9s linear
margin: 0 14px
Play/Pause Button

shape: circle, 50×50px
background: rgba(255,255,255,0.12)
backdrop-filter: blur(12px)
icon: filled SVG, 22×22px, white
icon-offset: play icon gets margin-left: 2px (optical centering)
Skip Buttons (⏮ ⏭)

icon-size: 28×28px
fill: #ffffff
background: none
padding: 4px
Frosted Icon Button (overlay on art)

shape: circle, 28×28px
background: rgba(0,0,0,0.40)
backdrop-filter: blur(8px)
icon-size: 15×15px
icon-color: rgba(255,255,255,0.75)
position: absolute, top: 10px
Heart / Like Button

icon-size: 19×19px
inactive: stroke rgba(255,255,255,0.35), fill none
active:   stroke #fc3c44, fill #fc3c44
AirPlay Row

layout: flex, center, gap 4px
icon: 16×16, stroke rgba(255,255,255,0.35)
label: "iPhone" or output name, 10px, text-tertiary
List Screen Layout (Library / Up Next)
header:
  padding: 16px 14px 6px
  text: large-title token

row:
  padding: 10px 14px
  height: ~44px (natural)
  border-bottom: 1px solid rgba(255,255,255,0.07)
  background-active: rgba(255,255,255,0.06)

row—two-line:
  primary:   body token, #fff
  secondary: micro token, text-tertiary, margin-top 1px

row—disclosure:
  trailing chevron: 8×13px SVG, stroke rgba(255,255,255,0.25), strokeWidth 1.8

row—queue-item:
  leading thumbnail: 38×38px, border-radius 8px, object-fit cover
  active row: primary text = #fc3c44, weight 600
  active indicator: EQ bars animation (3 bars, widths [3px], heights [10,14,8]px, color #fc3c44)

EQ animation:
  @keyframes eq { from { transform: scaleY(0.3) } to { transform: scaleY(1.0) } }
  transform-origin: bottom
  duration per bar: 0.50s, 0.63s, 0.76s   ease-in-out, infinite alternate
Spacing System
screen-horizontal-padding: 14px
section-top-padding:        16px
row-vertical-padding:       10px (single-line) / 9px (two-line with thumbnail)
icon-button-margin:         12px from edge
control-row-horizontal-pad: 20px
element-gap (info row):     10px
Interaction / Motion
all buttons:     no default browser styles (background:none, border:none)
active feedback: opacity or scale transform — do NOT use box-shadow glow
transitions:     progress bar width → 0.9s linear only; all else 0s or CSS default
scrollable lists: overflow-y: auto, scrollbar-width: none (hidden scrollbar)
What NOT to do
✗ Rounded pill play button with solid color fill
✗ Glowing drop-shadows on controls
✗ Nav dots / tab bars at bottom
✗ Card components with border-radius + background for track info
✗ Gradient buttons
✗ Album art smaller than full-width
✗ Font sizes below 9px
✗ Any color other than #fc3c44 for interactive/active states