#!/usr/bin/env python3
"""Plexify: a Plex client for the FruitBasket phone.
Values (set by app.c): INT(0) elapsed ms, INT(1) length ms, INT(2) bit 0 playing, bit 1 shuffle, bit 2 Triangle opens us,
bit 3 the home screen widget is shown. Higher bits identify list types, the A–Z picker,
and the active controller keyboard bank.
TEXT(0) title, TEXT(1) artist; the list of the page on screen in two labels over each other, "~n~" between lines:
TEXT(2) white (per row "title~n~ ", then a blank line and the range line), TEXT(3) grey (per row " ~n~artist"). Inline
color codes (~c~, ~m~, ~COLOR_GREY~...) did not change the color on the console, and shifted the rows.
TEXT(4) radio feed state; TEXT(5) list heading or the search input."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '../FruitBasket'), 'sdk/layout'))   # the SDK
from phonekit import App
from phonekit.ui import *
from phonekit.game import set_bool
from PIL import Image
import phonekit.ui as ui
from author import ABOUT

ART = 'audio_mix_the_vault'   # The radio applies album artwork to this existing texture.
ACCENT = 'COLOR_VALUE_POSITIVE'; CARD = 'COLOR_GRAY_XDARK'; MUTED = 'COLOR_TEXT_LIGHT_EMPHASIS_LOW'
ACCENT_RGBA = (0x1D, 0xB9, 0x54, 0xFF)
MED = 'COLOR_TEXT_LIGHT_EMPHASIS_MEDIUM'; WHITE = 'COLOR_PURE_WHITE'
BLACK = 'COLOR_PURE_BLACK'
STATE = INT(2)
def bit(b, on=True):
    return [mode | player for mode in (0, 16, 48, 112) for player in range(16) if bool(player & b) == on]
PLAYING, PAUSED, SHUF_ON, TRI_ON, TRI_OFF = bit(1), bit(1, False), bit(2), bit(4), bit(4, False)
WIDGET_ON = bit(8)

TABS = ['Now Playing', 'Up Next', 'Library', 'Search']
LIBRARY, SEARCH, SEARCH_INPUT, SETTINGS = range(2, 6)
LIBRARY_SECTIONS = [('FF_PREV', 'Artists'), ('FF_PLAYPAUSE', 'Albums'), ('FF_NEXT', 'Genres'), ('FF_SHUFFLE', 'Songs')]
ROW_EVENTS = tuple('FF_ROW%d' % i for i in range(7))
ADD_EVENTS = tuple('FF_ADD%d' % i for i in range(7))
KEY_EVENTS = ROW_EVENTS + ADD_EVENTS
# The SDK has 32 registered events. Library, A–Z and Search interpret these in their respective views.
JUMP_EVENTS = KEY_EVENTS + ('FF_PREV', 'FF_PLAYPAUSE', 'FF_NEXT', 'FF_SHUFFLE',
                           'FF_PGPREV', 'FF_PGNEXT', 'FF_PGBACK', 'FF_PGFWD', 'FF_LIBRARY_BACK',
                           'FF_REFRESH', 'FF_PLAY_ALBUM', 'FF_TRIANGLE', 'FF_WIDGET')
JUMP_LETTERS = '#ABCDEFGHIJKLMNOPQRSTUVWXYZ'
KEY_BANKS = ('ABCDEFGHIJKLMN', 'OPQRSTUVWXYZ', "0123456789'-&")
TAB_H = 120
ROWS = 7                      # list rows per screen (app.c ROWS)
# The list is one label (TEXT(2), two lines per row: title, artist) over ROWS focusable rows, so a row must be exactly
# two of its lines tall. A line of game text is ~1.34 x the point size (measured on the console: 51 units at 38 pt).
LIST_PT = 38
LINE = 51
ROW_H = 2 * LINE
W = 800                       # list width

def tab_bar():
    """Four text tabs with an accent marker and focus on the current tab."""
    page = SEARCH if app.current_page == SEARCH_INPUT else app.current_page
    w = 864 // len(TABS); items = []
    for i, t in enumerate(TABS):
        cur = page == i
        mark = [accent('IMG_TabMark', LP(w - 80, 6, ha='HALIGN_CENTER', va='VALIGN_TOP'))] if cur else []
        look = [rect('RECT_TabHi', color=CARD, lp=FILL(), binding=focus_binding())] + mark + [
                label('TXT_Tab', t, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE if cur else MUTED, size=31)]
        items.append(panel('TAB_%d_%d' % (page, i), look, LP(w, TAB_H), page_link(i, page)))
    sf = set_focus(page) if page < len(TABS) else None
    tabs = stack('STACK_Tabs', items, LP(ha='HALIGN_CENTER'), horizontal=True, padding=0,
                 behaviors=[row_nav(restore=True)] + ([sf[0]] if sf else []), binding=sf[1] if sf else None)
    return [panel('PAN_TabBar', [rect('RECT_TabBg', color='COLOR_BACKGROUND_XDARK', lp=FILL()),
                                 rect('RECT_TabTop', color=CARD, lp=LP(h=2)), tabs], LP(h=TAB_H, va='VALIGN_BOTTOM'))]

# The Plexify artwork in icon.png, or FF_ICON.

def header_items():
    """About at the top left, Settings at the top right; Back on those two pages."""
    p = app.current_page
    if p in (ui.ABOUT, SETTINGS): return [app.back_button()]
    if p == SEARCH_INPUT: return []
    st = panel('BTN_Settings_%d' % p, [rect('RECT_Focus', style='WIDGET_FOCUS_ADORNMENT', radius=24, binding=focus_binding()),
               label('TXT_Settings', 'Settings', 'WIDGET_SUBHEADER_TEXT', CENTER(), color=app.header_text_color, size=40)],
               LP(200, 80, va='VALIGN_CENTER'), page_link(SETTINGS, p))
    # a horizontal stack (Left / Right step through a stack's children; in a panel, and by position, Right from About found nothing)
    gap = rect('RECT_HeaderGap', color='COLOR_PURE_BLACK', alpha=0, lp=LP(864 - 8 - 180 - 200 - 8, 80))
    return [stack('STACK_HeaderRow_%d' % p, [app.about_button(), gap, st], LP(h=80, va='VALIGN_CENTER'), horizontal=True, padding=0, behaviors=[row_nav()])]

ICON = os.environ.get('FF_ICON') or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icon.png')
app = App(name='Plexify', title='Plexify', slug='fruityfish', glyph='NOTIFICATION_HEADPHONES', icon=ICON, card=True, card_art=ART, card_controls=True,
          header_color=ACCENT,
          about=ABOUT,
          header_items=header_items, parents={SEARCH_INPUT: SEARCH, SETTINGS: 0},
          version='0.1.12-plex', changes='Plexify app icon and full album covers',
          footer_items=tab_bar, footer_height=TAB_H, tab_hotkey=len(TABS),
          requires=[('Plexify radio', 'github.com/Bentley734/Plexify')],
          depends=['fruityfish_radio'],   # the radio payload (repo/fruityfish.json: ../FruityFish)
          description='Your Plex music in the car')

# The icon is picture 0. The compatibility host recognizes this static theme asset at picture 1.
ACCENT_TEXTURE = app.picture(Image.new('RGBA', (128, 128), ACCENT_RGBA), 128, 0.35, tex='vehicle_underglow_off')


def accent(name, lp, binding=None):
    return image(name, ACCENT_TEXTURE, lp, binding=binding)


def primary_button(ev, w, h, content):
    face = panel('PAN_Primary', [accent('IMG_Primary', FILL()), content], FILL())
    return button(ev, ' ', w, h, bg=ACCENT, content=face)


def skip_glyph(back):          # |< or >| from the game's play triangle and a bar
    tri = image('IMG_Tri', 'audio_play', CENTER(64, 64), color=WHITE, flip=back)
    bar = rect('RECT_Bar', color=WHITE, radius=4, lp=CENTER(10, 52))
    return stack('STACK_Glyph', [bar, tri] if back else [tri, bar], CENTER(), horizontal=True, padding=0)
def playpause():               # pause bars while playing, play triangle while paused
    bars = [rect('RECT_PauseBar%d' % i, color=BLACK, radius=5, lp=CENTER(20, 68), alpha=0,
                 binding=bind_alpha(STATE, {v: 100 for v in PLAYING}, default=0)) for i in range(2)]
    # The game applies Alpha to the rectangles themselves.
    pause = stack('STACK_Pause', bars, CENTER(), horizontal=True, padding=20)
    # The play triangle is a texture: an image inside a panel that starts hidden never gets its texture (blank button),
    # so it stays in the tree and fades with Alpha instead.
    play = image('IMG_Play', 'audio_play', CENTER(84, 84, m=(10, 0, 0, 0)), color='COLOR_PURE_BLACK',
                 binding=bind_alpha(STATE, {v: 100 for v in PAUSED}, default=0))
    return panel('PAN_PlayPause', [pause, play], CENTER())
def shuffle_look():            # "Shuffle", in the accent color while on
    return panel('PAN_Shuffle', [label('TXT_Shuffle', 'Shuffle', 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE, size=40),
                                accent('IMG_ShuffleOn', LP(12, 12, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 8, 0)),
                                       bind_alpha(STATE, {v: 100 for v in SHUF_ON}, default=0))], CENTER())

@app.screen
def screen():
    A = 480   # album art size
    art = panel('PAN_Art', [rect('RECT_ArtBg', color=CARD, radius=24), image('IMG_Art', ART, CENTER(A, A))], LP(A, A, ha='HALIGN_CENTER', m=(0, 16, 0, 0)))
    title = label('TXT_Title', ' ', 'WIDGET_HEADER_TEXT', LP(600, ha='HALIGN_CENTER', m=(0, 20, 0, 0)), color=WHITE,
                  behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(0)))
    artist = label('TXT_Artist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(600, ha='HALIGN_CENTER'), color=MED,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(1)))
    feed = label('TXT_FeedState', 'Waiting for car radio - select The Vault', 'WIDGET_SUBHEADER_TEXT', LP(700, 72, ha='HALIGN_CENTER'),
                 color=MUTED, size=30, wrap=True, halign='CENTER', binding=bind_text(TEXT(4)))
    progress = meter('METER_Progress', 600, binding=bind_meter(INT(0), INT(1)))
    times = panel('PAN_Times', [
        label('TXT_Elapsed', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT'), color=MUTED, size=40, binding=bind('RawText', INT(0), time=True)),
        label('TXT_Remaining', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT'), color=MUTED, size=40, binding=bind('RawText', INT(1), time=True))],
        LP(600, ha='HALIGN_CENTER'))
    transport = stack('STACK_Transport', [button('FF_PREV', 'Prev', 160, 160, content=skip_glyph(True)),
                                          primary_button('FF_PLAYPAUSE', 200, 200, playpause()),
                                          button('FF_NEXT', 'Next', 160, 160, content=skip_glyph(False))],
                      LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), horizontal=True, padding=48, behaviors=[row_nav()])
    extras = stack('STACK_Extras', [button('FF_SHUFFLE', 'Shuffle', 220, 100, content=shuffle_look())],
                   LP(ha='HALIGN_CENTER'), horizontal=True, padding=24, behaviors=[row_nav()])   # (volume buttons: later)
    return stack('STACK_Player', [art, title, artist, feed, progress, times, transport, extras], LP(), padding=12)

def switch_row(name, text, ev, on):
    """A row with an on/off switch (shown for the STATE values in on). Cross or Left / Right flip it (ev)."""
    def face(enabled):
        side = 'HALIGN_RIGHT' if enabled else 'HALIGN_LEFT'
        return [rect('RECT_SwitchBg', color=ACCENT if enabled else 'COLOR_GRAY_MID', radius=28, lp=FILL()),
                rect('RECT_SwitchKnob', color=WHITE, radius=24, lp=LP(48, 48, ha=side, va='VALIGN_CENTER', m=(4, 0, 4, 0)))]
    active = panel('PAN_SwitchOn', face(True), FILL(), binding=bind_alpha(STATE, {v: 100 for v in on}, default=0))
    sw = panel('PAN_Switch', [*face(False), active], LP(96, 56, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 24, 0)))
    look = [rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding()),
            label('TXT_' + name, text, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(24, 0, 0, 0)), color=WHITE, size=34),
            sw]
    return panel('BTN_' + name, look, LP(640, 80, ha='HALIGN_CENTER'), [focusable(), selectable(event(ev)), adjustable(ev)])

def settings():
    """The switches: Triangle on the phone's home screen opens Plexify (its prompt says so); the home screen widget
    (the card) shown. They sit in a navigable column of their own: a bare focusable between the player's navigable
    rows was skipped (Down from Shuffle went straight to the tabs)."""
    rows = [switch_row('Triangle', 'Triangle opens Plexify', 'FF_TRIANGLE', TRI_ON),
            switch_row('Widget', 'Home screen widget', 'FF_WIDGET', WIDGET_ON)]
    return stack('STACK_Settings', rows, LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), padding=8, behaviors=[nav(None)])

def queue_button(page, index):
    add = panel('BTN_Add_%d_%d' % (page, index),
                 [rect('RECT_AddBg', color=CARD, radius=ROW_H // 2, lp=CENTER(72, 72)),
                  label('TXT_Add', '+', 'WIDGET_HEADER_TEXT', CENTER(), color=WHITE, size=48),
                  accent('IMG_AddHi', CENTER(72, 72), focus_binding()),
                  label('TXT_AddHi', '+', 'WIDGET_HEADER_TEXT', CENTER(), color=BLACK, size=48, binding=focus_binding())],
                 LP(ROW_H, ROW_H), [focusable(), selectable(event(ADD_EVENTS[index]))])
    return visible_when(add, 16, 'GREATER_EQUAL')


def track_list(library):
    """ROWS focusable two-line rows over one multi-line label (TEXT(2)). Cross on a row posts FF_ROW<i> (play it); in
    the Library, Right goes to its + (FF_ADD<i>: add it to the queue). Under the list: the range line, then paging."""
    p = app.current_page
    rows = []; rw = W - (ROW_H + 16 if library else 0)
    for i in range(ROWS):
        hi = rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding())
        rowb = panel('BTN_Row_%d_%d' % (p, i), [hi], LP(rw, ROW_H), [focusable(), selectable(event(ROW_EVENTS[i]))])
        if library:
            row = stack('STACK_Row%d' % i, [rowb, queue_button(p, i)], LP(W, ROW_H),
                        horizontal=True, padding=16, behaviors=[row_nav()])
            if i == 0:
                # A letter selection hides the picker. Return focus to the
                # first song or group so Cross can open the result directly.
                take_first_on_mode(row, range(-16, 48))
            rows.append(row)
        else:
            rows.append(rowb)
    focus_col = stack('STACK_Rows', rows, LP(W, ROW_H * ROWS, va='VALIGN_TOP'), padding=0, behaviors=[nav(None)])
    def text(name, color, t): return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(rw - 56, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(28, 0, 0, 0)),
                                           color=color, size=LIST_PT, halign='LEFT', binding=bind_text(TEXT(t)))
    # The Library's scroll column can enter the list through this direct
    # navigable. The inner grouped column still handles Up/Down between rows.
    lst = panel('PAN_List', [focus_col, text('TXT_List', WHITE, 2), text('TXT_ListArtists', MUTED, 3)],
                LP(W, ROW_H * ROWS + 2 * LINE, ha='HALIGN_CENTER'), [nav()] if library or p == SEARCH else None)
    pg = [button('FF_PGPREV', 'Previous', 220, 88, size=34), button('FF_PGNEXT', 'More', 220, 88, size=34)]
    if library: pg = [button('FF_PGBACK', '\u2212 100', 150, 88, size=34)] + pg + [button('FF_PGFWD', '+ 100', 150, 88, size=34)]
    paging = stack('STACK_Paging', pg, LP(ha='HALIGN_CENTER'), horizontal=True, padding=16, behaviors=[row_nav()])
    return [visible_when(n, -32, 'GREATER') for n in (lst, paging)] if library else [lst, paging]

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
                 + info('Plex setup', ['Edit /data/fruityfish/plex.txt over FTP:', 'url=http://your-server:32400', 'token=your Plex token'])
                 + info('Library selection', ['Optional: section_id, playlist or playlist_id', 'Refresh library after changing the file.']), LP(m=(0, 16, 0, 0)), padding=8)

@app.page(1)
def up_next():
    rows = stack('STACK_ListPage', track_list(False), LP(), padding=8)
    return stack('STACK_UpNext', [now_row(), heading('Next up'), rows], LP(), padding=8)

def visible_when(node, value, op=None):
    """Hide a navigable with its contents, so an inactive row takes no input."""
    node[3].insert(node[3].index(kid(node, 'Name')), bind_if('Visible', STATE, value, op=op))
    set_bool(node, 'Visible', False)
    return node


def control_row(name, controls, spacing=12):
    return stack(name, controls, LP(ha='HALIGN_CENTER'), horizontal=True, padding=spacing, behaviors=[row_nav()])


def action_link(name, caption, page, width=320):
    return panel(name, [rect('RECT_LinkBg', color=CARD, radius=27, lp=FILL()),
                        rect('RECT_LinkFocus', style='WIDGET_FOCUS_ADORNMENT', radius=27, lp=FILL(), binding=focus_binding()),
                        label('TXT_Link', caption, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE, size=34)],
                 LP(width, 74), page_link(page))


def section_line(fallback):
    title = label('TXT_ListHeading', fallback, 'WIDGET_HEADER_TEXT',
                  LP(W - 56, ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(28, 0, 0, 0)),
                  color=WHITE, size=36, binding=bind_text(TEXT(5)), behaviors=[marquee()])
    return panel('PAN_ListHeading', [title], LP(W, 76, ha='HALIGN_CENTER'))


def key_rows(name, characters, events, columns, width, gap):
    for start in range(0, len(characters), columns):
        keys = []
        for index in range(start, min(start + columns, len(characters))):
            key = button(events[index], characters[index], width, 76, size=37, radius=16)
            set_text(kid(key, 'Name'), 'BTN_%s_%d' % (name, index))
            keys.append(key)
        yield control_row('STACK_%s_%d' % (name, start // columns), keys, gap)


def take_first_on_mode(navigable, values):
    """On a mode change, focus the first direct child of this navigation row."""
    group = kid(kid(navigable, 'BehaviorSet'), 'Behaviors')
    take_flag(kids(group, 'Item')[0])
    focus, _ = set_focus(0)
    group[3].append(focus)
    navigable[3].insert(navigable[3].index(kid(navigable, 'Name')),
                       bind_map('BehaviorSet.Behaviors.setFocus.FocusIndex', STATE,
                                {value: 0 for value in values}, default=127))


def letter_picker():
    rows = list(key_rows('Jump', JUMP_LETTERS, JUMP_EVENTS, 9, 84, 4))
    take_first_on_mode(rows[0], range(-48, -32))
    close = button('FF_JUMP', 'Close A–Z', 230, 68, size=32)
    set_text(kid(close, 'Name'), 'BTN_CloseJump')
    rows.append(control_row('STACK_CloseJump', [close]))
    picker = stack('STACK_LetterPicker', rows, LP(W, ha='HALIGN_CENTER'), padding=8, behaviors=[nav(None)])
    return visible_when(picker, -32, 'LESS_EQUAL')


def search_back():
    return visible_when(button('FF_LIBRARY_BACK', 'Back', 154, 68, size=32), 16, 'GREATER_EQUAL')


def play_album():
    return visible_when(control_row('STACK_PlayAlbum', [primary_button('FF_PLAY_ALBUM', 330, 72,
                 label('TXT_PlayAlbum', 'Play album', 'WIDGET_HEADER_TEXT', CENTER(), color=BLACK, size=36))]),
                 64, 'GREATER_EQUAL')


@app.page(LIBRARY)
def library():
    chips = []
    for ev, name in LIBRARY_SECTIONS:
        chips.append(panel('BTN_Browse' + name, [rect('RECT_BrowseBg', color=CARD, radius=30, lp=FILL()),
                           rect('RECT_BrowseFocus', color='COLOR_GRAY_DARK', radius=30, lp=FILL(), binding=focus_binding()),
                           accent('IMG_BrowseFocus', LP(94, 6, ha='HALIGN_CENTER', va='VALIGN_BOTTOM', m=(0, 0, 0, 6)), focus_binding()),
                           label('TXT_Browse', name, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE, size=32)],
                           LP(184, 64), [focusable(), selectable(event(ev))]))
    categories = visible_when(control_row('STACK_Browse', chips), -32, 'GREATER')
    jump_row = visible_when(control_row('STACK_JumpOpen', [button('FF_JUMP', 'Jump to letter', 300, 72, size=35)]), 32, 'LESS')
    jump = visible_when(panel('PAN_JumpAction', [jump_row], LP(W, 72, ha='HALIGN_CENTER'), [nav()]), 0, 'GREATER_EQUAL')
    section = section_line('Songs')
    back = visible_when(button('FF_LIBRARY_BACK', 'Back', 132, 68, size=32), 32, 'GREATER_EQUAL')
    albums_back = visible_when(button('FF_LIBRARY_BACK', 'Back', 132, 68, size=32), 0, 'LESS')
    set_text(kid(albums_back, 'Name'), 'BTN_ArtistAlbumsBack')
    actions = visible_when(control_row('STACK_LibraryActions', [button('FF_REFRESH', 'Refresh library', 340, 68, size=34), back, albums_back]),
                           -32, 'GREATER')
    # Keep each navigation row and the list directly accessible from the scroll column.
    return stack('STACK_Library', [categories, section, jump, letter_picker(), play_album(), *track_list(True), actions], LP(), padding=8)


@app.page(SEARCH)
def search():
    edit = control_row('STACK_SearchEdit', [action_link('BTN_SearchEdit', 'Enter search', SEARCH_INPUT), search_back()])
    return stack('STACK_Search', [edit, section_line('Search'), play_album(), *track_list(False)], LP(), padding=8)


@app.page(SEARCH_INPUT)
def search_input():
    banks = control_row('STACK_KeyboardBanks', [button(ev, name, 202, 68, size=33) for ev, name in
                        zip(('FF_PREV', 'FF_PLAYPAUSE', 'FF_NEXT'), ('A–N', 'O–Z', '123'))])
    letters = []
    for bank, chars in enumerate(KEY_BANKS):
        state = 128 + 16 * bank
        rows = stack('STACK_KeyboardBank%d' % bank, list(key_rows('Keyboard%d' % bank, chars, KEY_EVENTS, 7, 100, 6)),
                     LP(W, 160, ha='HALIGN_CENTER'), padding=8, behaviors=[nav(None)])
        if bank < 2:
            visible_when(rows, state + 15, 'LESS_EQUAL')
        if bank == 1:
            rows = panel('PAN_KeyboardMiddle', [rows], LP(W, 160, ha='HALIGN_CENTER'), [nav()])
        if bank:
            visible_when(rows, state, 'GREATER_EQUAL')
        letters.append(rows)
    edits = control_row('STACK_KeyboardEdits', [button('FF_PGPREV', 'Space', 258, 72, size=33),
                        button('FF_PGNEXT', 'Delete', 202, 72, size=33), button('FF_REFRESH', 'Clear', 160, 72, size=33)])
    done = control_row('STACK_SearchDone', [action_link('BTN_SearchDone', 'Show results', SEARCH)])
    return stack('STACK_SearchInput', [section_line('Enter artist, album, or song'), banks, *letters, edits, done], LP(), padding=8)

if __name__ == '__main__':
    app.main()
