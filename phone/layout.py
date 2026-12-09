#!/usr/bin/env python3
"""FruityFish: a Jellyfin client: the radio's remote (a FruitBasket app: FruitBasket/docs/apps.md). Pages: 0 Now Playing, 1 Up Next (the
queue, then what plays after), 2 Library (every track; Cross plays, + queues), tab bar at the bottom.
Values (set by app.c): INT(0) elapsed ms, INT(1) length ms, INT(2) bit 0 playing, bit 1 shuffle, bit 2 Triangle opens us,
bit 3 the home screen widget is shown;
TEXT(0) title, TEXT(1) artist; the list of the page on screen in two labels over each other, "~n~" between lines:
TEXT(2) white (per row "title~n~ ", then a blank line and the range line), TEXT(3) grey (per row " ~n~artist"). Inline
color codes (~c~, ~m~, ~COLOR_GREY~...) did not change the color on the console, and shifted the rows."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '../FruitBasket'), 'sdk/layout'))   # the SDK
from phonekit import App
from phonekit.ui import *
import phonekit.ui as ui
from author import ABOUT, CREDITS

ART = 'audio_mix_the_vault'   # The Vault's wheel icon: the radio paints the current track's cover into it
ACCENT = 'COLOR_THEME_ACCENT_PRIMARY'; CARD = 'COLOR_GRAY_XDARK'; MUTED = 'COLOR_TEXT_LIGHT_EMPHASIS_LOW'
MED = 'COLOR_TEXT_LIGHT_EMPHASIS_MEDIUM'; WHITE = 'COLOR_PURE_WHITE'
STATE = INT(2)                # bit 0 playing, bit 1 shuffle, bit 2 Triangle on the home screen opens FruityFish, bit 3 widget shown
def bit(b, on=True): return [v for v in range(16) if bool(v & b) == on]   # the values where one bit of STATE is (not) set
PLAYING, PAUSED, SHUF_ON, SHUF_OFF, TRI_ON, TRI_OFF = bit(1), bit(1, False), bit(2), bit(2, False), bit(4), bit(4, False)
WIDGET_ON = bit(8)

TABS = ['Now Playing', 'Up Next', 'Library']
TAB_H = 120
ROWS = 7                      # list rows per screen (app.c ROWS)
# The list is one label (TEXT(2), two lines per row: title, artist) over ROWS focusable rows, so a row must be exactly
# two of its lines tall. A line of game text is ~1.34 x the point size (measured on the console: 51 units at 38 pt).
LIST_PT = 38
LINE = 51
ROW_H = 2 * LINE
W = 800                       # list width

def tab_bar():
    """Now Playing / Up Next / Library: text tabs, the current one in the accent color; entering the bar lands on it."""
    w = 864 // len(TABS); items = []
    for i, t in enumerate(TABS):
        cur = app.current_page == i
        mark = [rect('RECT_TabMark', color=ACCENT, lp=LP(w - 120, 6, ha='HALIGN_CENTER', va='VALIGN_TOP'))] if cur else []   # (none on the
        look = [rect('RECT_TabHi', color=CARD, lp=FILL(), binding=focus_binding())] + mark + [                   # others: the bar's line shows)
                label('TXT_Tab', t, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE if cur else MUTED, size=34)]
        items.append(panel('TAB_%d_%d' % (app.current_page, i), look, LP(w, TAB_H), page_link(i, app.current_page)))
    sf = set_focus(app.current_page) if app.current_page < len(TABS) else None
    tabs = stack('STACK_Tabs', items, LP(ha='HALIGN_CENTER'), horizontal=True, padding=0,
                 behaviors=[row_nav(restore=True)] + ([sf[0]] if sf else []), binding=sf[1] if sf else None)
    return [panel('PAN_TabBar', [rect('RECT_TabBg', color='COLOR_BACKGROUND_XDARK', lp=FILL()),
                                 rect('RECT_TabTop', color=CARD, lp=LP(h=2)), tabs], LP(h=TAB_H, va='VALIGN_BOTTOM'))]

# The icon: icon.png (our own J on a purple gradient; not Jellyfin's logo - see their branding rules), or FF_ICON

SETTINGS = 3                  # the Settings page (top right; not a tab)
def header_items():
    """About at the top left, Settings at the top right; Back on those two pages."""
    p = app.current_page
    if p in (ui.ABOUT, SETTINGS): return [app.back_button()]
    st = panel('BTN_Settings_%d' % p, [rect('RECT_Focus', style='WIDGET_FOCUS_ADORNMENT', radius=24, binding=focus_binding()),
               label('TXT_Settings', 'Settings', 'WIDGET_SUBHEADER_TEXT', CENTER(), color=app.header_text_color, size=40)],
               LP(200, 80, va='VALIGN_CENTER'), page_link(SETTINGS, p))
    # a horizontal stack (Left / Right step through a stack's children; in a panel, and by position, Right from About found nothing)
    gap = rect('RECT_HeaderGap', color='COLOR_PURE_BLACK', alpha=0, lp=LP(864 - 8 - 180 - 200 - 8, 80))
    return [stack('STACK_HeaderRow_%d' % p, [app.about_button(), gap, st], LP(h=80, va='VALIGN_CENTER'), horizontal=True, padding=0, behaviors=[row_nav()])]

ICON = os.environ.get('FF_ICON') or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icon.png')
app = App(name='FruityFish', slug='fruityfish', glyph='NOTIFICATION_HEADPHONES', icon=ICON, card=True, card_art=ART, card_controls=True,
          about=ABOUT, header_items=lambda: header_items(), parents={SETTINGS: 0}, credits=CREDITS, version='0.1', changes='First release', footer_items=tab_bar, footer_height=TAB_H, tab_hotkey=len(TABS),
          requires=[('FruityFish radio', 'github.com/hadobedo/FruityFish')],
          depends=['fruityfish_radio'],   # the radio payload (repo/fruityfish.json: ../FruityFish)
          description='Your Jellyfin music in the car')

def skip_glyph(back):          # |< or >| from the game's play triangle and a bar
    tri = image('IMG_Tri', 'audio_play', CENTER(64, 64), color=WHITE, flip=back)
    bar = rect('RECT_Bar', color=WHITE, radius=4, lp=CENTER(10, 52))
    return stack('STACK_Glyph', [bar, tri] if back else [tri, bar], CENTER(), horizontal=True, padding=0)
def playpause():               # pause bars while playing, play triangle while paused
    pause = stack('STACK_Pause', [rect('RECT_PauseBar', color='COLOR_PURE_BLACK', radius=5, lp=CENTER(20, 68)) for _ in range(2)],
                  CENTER(), horizontal=True, padding=20, binding=bind_alpha(STATE, {v: 100 for v in PLAYING}, default=0))
    # The play triangle is a texture: an image inside a panel that starts hidden never gets its texture (blank button),
    # so it stays in the tree and fades with Alpha instead.
    play = image('IMG_Play', 'audio_play', CENTER(84, 84, m=(10, 0, 0, 0)), color='COLOR_PURE_BLACK',
                 binding=bind_alpha(STATE, {v: 100 for v in PAUSED}, default=0))
    return panel('PAN_PlayPause', [pause, play], CENTER())
def shuffle_look():            # "Shuffle", in the accent color while on
    def look(name, color, on): return label(name, 'Shuffle', 'WIDGET_SUBHEADER_TEXT', CENTER(), color=color, size=40,
                                            binding=bind_alpha(STATE, {v: 100 for v in on}, default=0))
    return panel('PAN_Shuffle', [look('TXT_ShufOff', WHITE, SHUF_OFF), look('TXT_ShufOn', ACCENT, SHUF_ON)], CENTER())

@app.screen
def screen():
    A = 480   # album art size
    art = panel('PAN_Art', [rect('RECT_ArtBg', color=CARD, radius=24), image('IMG_Art', ART, CENTER(A, A))], LP(A, A, ha='HALIGN_CENTER', m=(0, 16, 0, 0)))
    title = label('TXT_Title', ' ', 'WIDGET_HEADER_TEXT', LP(600, ha='HALIGN_CENTER', m=(0, 20, 0, 0)), color=WHITE,
                  behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(0)))
    artist = label('TXT_Artist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(600, ha='HALIGN_CENTER'), color=MED,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(1)))
    progress = meter('METER_Progress', 600, binding=bind_meter(INT(0), INT(1)))
    times = panel('PAN_Times', [
        label('TXT_Elapsed', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT'), color=MUTED, size=40, binding=bind('RawText', INT(0), time=True)),
        label('TXT_Remaining', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT'), color=MUTED, size=40, binding=bind('RawText', INT(1), time=True))],
        LP(600, ha='HALIGN_CENTER'))
    transport = stack('STACK_Transport', [button('FF_PREV', 'Prev', 160, 160, content=skip_glyph(True)),
                                          button('FF_PLAYPAUSE', ' ', 200, 200, bg=ACCENT, content=playpause()),
                                          button('FF_NEXT', 'Next', 160, 160, content=skip_glyph(False))],
                      LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), horizontal=True, padding=48, behaviors=[row_nav()])
    extras = stack('STACK_Extras', [button('FF_SHUFFLE', 'Shuffle', 220, 100, content=shuffle_look())],
                   LP(ha='HALIGN_CENTER'), horizontal=True, padding=24, behaviors=[row_nav()])   # (volume buttons: later)
    return stack('STACK_Player', [art, title, artist, progress, times, transport, extras], LP(), padding=12)

def switch_row(name, text, ev, on):
    """A row with an on/off switch (shown for the STATE values in on). Cross or Left / Right flip it (ev)."""
    sw = switch('Sw', lambda: bind_alpha(STATE, {v: 100 for v in on}, default=0))
    look = [rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding()),
            label('TXT_' + name, text, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(24, 0, 0, 0)), color=WHITE, size=34),
            sw]
    return panel('BTN_' + name, look, LP(640, 80, ha='HALIGN_CENTER'), [focusable(), selectable(event(ev)), adjustable(ev)])

def settings():
    """The switches: Triangle on the phone's home screen opens FruityFish (its prompt says so); the home screen widget
    (the card) shown. They sit in a navigable column of their own: a bare focusable between the player's navigable
    rows was skipped (Down from Shuffle went straight to the tabs)."""
    rows = [switch_row('Triangle', 'Triangle opens FruityFish', 'FF_TRIANGLE', TRI_ON),
            switch_row('Widget', 'Home screen widget', 'FF_WIDGET', WIDGET_ON)]
    return stack('STACK_Settings', rows, LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), padding=8, behaviors=[nav(None)])

def track_list(library):
    """ROWS focusable two-line rows over one multi-line label (TEXT(2)). Cross on a row posts FF_ROW<i> (play it); in
    the Library, Right goes to its + (FF_ADD<i>: add it to the queue). Under the list: the range line, then paging."""
    p = app.current_page; rows = []; rw = W - (ROW_H + 16 if library else 0)
    for i in range(ROWS):
        hi = rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding())
        rowb = panel('BTN_Row_%d_%d' % (p, i), [hi], LP(rw, ROW_H), [focusable(), selectable(event('FF_ROW%d' % i))])
        if library:
            add = panel('BTN_Add_%d_%d' % (p, i), [rect('RECT_AddBg', color=CARD, radius=ROW_H // 2, lp=CENTER(72, 72)),
                                                  rect('RECT_AddHi', color=ACCENT, radius=ROW_H // 2, lp=CENTER(72, 72), binding=focus_binding()),
                                                  label('TXT_Add', '+', 'WIDGET_HEADER_TEXT', CENTER(), color=WHITE, size=48)],
                        LP(ROW_H, ROW_H), [focusable(), selectable(event('FF_ADD%d' % i))])
            rows.append(stack('STACK_Row%d' % i, [rowb, add], LP(W, ROW_H), horizontal=True, padding=16, behaviors=[row_nav()]))
        else:
            rows.append(rowb)
    focus_col = stack('STACK_Rows', rows, LP(W, ROW_H * ROWS, va='VALIGN_TOP'), padding=0, behaviors=[nav(None)])
    def text(name, color, t): return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(rw - 56, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(28, 0, 0, 0)),
                                           color=color, size=LIST_PT, halign='LEFT', binding=bind_text(TEXT(t)))
    lst = panel('PAN_List', [focus_col, text('TXT_List', WHITE, 2), text('TXT_ListArtists', MUTED, 3)], LP(W, ROW_H * ROWS + 2 * LINE, ha='HALIGN_CENTER'))
    pg = [button('FF_PGPREV', 'Previous', 220, 88, size=34), button('FF_PGNEXT', 'More', 220, 88, size=34)]
    if library: pg = [button('FF_PGBACK', '\u2212 100', 150, 88, size=34)] + pg + [button('FF_PGFWD', '+ 100', 150, 88, size=34)]
    paging = stack('STACK_Paging', pg, LP(ha='HALIGN_CENTER'), horizontal=True, padding=16, behaviors=[row_nav()])
    return stack('STACK_ListPage', [lst, paging], LP(), padding=8)

def now_row():
    """Up Next's top: the playing track as a row (cover, title, artist), like the rows under it but larger."""
    A = 128
    art = panel('PAN_NowArt', [rect('RECT_NowArtBg', color=CARD, radius=12), image('IMG_NowArt', ART, CENTER(A, A))], LP(A, A, va='VALIGN_CENTER'))
    txt = stack('STACK_NowText', [
        label('TXT_NowTitle', ' ', 'WIDGET_HEADER_TEXT', LP(W - A - 24), color=WHITE, size=44, behaviors=[marquee()], binding=bind_text(TEXT(0))),
        label('TXT_NowArtist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(W - A - 24), color=MED, size=36, behaviors=[marquee()], binding=bind_text(TEXT(1)))],
        LP(W - A - 24, va='VALIGN_CENTER'), padding=0)
    return stack('STACK_NowRow', [art, txt], LP(W, A, ha='HALIGN_CENTER', m=(0, 16, 0, 0)), horizontal=True, padding=24)

def heading(text_):
    return panel('PAN_Heading', [label('TXT_Heading', text_, 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_LEFT', m=(28, 0, 0, 0)), color=WHITE, size=40)],
                 LP(W, ha='HALIGN_CENTER', m=(0, 20, 0, 4)))   # left, in line with the rows' text

def info(name, lines):
    """Plain text lines under a heading."""
    return [heading(name)] + [label('TXT_Info', t, 'WIDGET_SUBHEADER_TEXT', LP(W - 56, ha='HALIGN_CENTER'), color=MED, size=32) for t in lines]

@app.page(SETTINGS)
def settings_page():
    return stack('STACK_SettingsPage', [heading('Settings'), settings()]
                 + info('Setup', ['Edit /data/fruityfish/jellyfin.txt over FTP:', 'url (your server) and api_key', '(Jellyfin: Dashboard > API Keys > +)'])
                 + info('Coming soon', ['Proper Jellyfin login with', 'username and password']), LP(m=(0, 16, 0, 0)), padding=8)

@app.page(1)
def up_next():
    return stack('STACK_UpNext', [now_row(), heading('Next up'), track_list(False)], LP(), padding=8)

@app.page(2)
def library():
    # Refresh: the radio loads the Jellyfin library again (new albums without restarting it)
    refresh = stack('STACK_Refresh', [button('FF_REFRESH', 'Refresh library', 340, 80, size=34)], LP(ha='HALIGN_CENTER'),
                    horizontal=True, behaviors=[row_nav()])
    return stack('STACK_Library', [track_list(True), refresh], LP(m=(0, 16, 0, 0)), padding=8)

if __name__ == '__main__':
    app.main()
