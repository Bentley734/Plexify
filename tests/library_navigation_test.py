"""Check generated Library, A–Z picker, Search, and controller keyboard navigation."""

import argparse
from collections import Counter
from pathlib import Path
import struct
import sys


root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--fruitbasket", type=Path, default=root / "FruitBasket")
parser.add_argument("--screen", type=Path, default=root / "phone/build/rbf/screen.rbf")
args = parser.parse_args()
sys.path.insert(0, str(args.fruitbasket.resolve() / "sdk/layout"))

from phonekit.game import attr, find, kid, kids, named, text
from phonekit.rbftree import parse


def children(node):
    return kids(kid(node, "Children"), "Item")


def name(node):
    return text(kid(node, "Name"))


def behaviors(node):
    return {attr(item, "type"): item for bs in kids(node, "BehaviorSet")
            for item in kids(kid(bs, "Behaviors"), "Item")}

def visible_when(node):
    links = kids(kid(kid(node, "BindingSet"), "LinkRequests"), "Item")
    link, = [item for item in links if text(kid(kid(item, "MemberPath"), "Path")) == "Visible"]
    converter = kid(link, "Converter")
    value = next(attr[3] for attr in kid(converter, "TargetValue")[3]
                 if attr[0] == "A" and attr[1] == "value")
    return text(kid(converter, "Operator")), struct.unpack("<q", value)[0]


def alpha_by_state(node):
    link = kid(kid(kid(node, "BindingSet"), "LinkRequests"), "Item")
    assert text(kid(kid(link, "MemberPath"), "Path")) == "Alpha"
    assert text(kid(kid(link, "BindingSetup"), "Path")) == "PhoneAppUI._widgetHeaderText"
    converter = kid(link, "Converter")

    def field(node, name):
        return next(field[3] for field in node[3] if field[0] == "A" and field[1] == name)

    entries = kids(kid(converter, "Dictionary"), "Item")
    values = {int(field(entry, "key")[2:]): struct.unpack("<q", field(entry, "value"))[0] for entry in entries}
    return values, struct.unpack("<q", field(converter, "Default"))[0]


nav = "uiScreenNavigationBehavior"
focusable = "uiScreenFocusableBehavior"
set_focus = "uiSetFocusOnNavigableBehavior"
_, tree = parse(args.screen.read_bytes())
assert text(kid(named(tree, "TXT_Header"), "RawText")) == "Plexify"
pause = named(tree, "STACK_Pause")
assert not kids(pause, "BindingSet")
glyphs = [*children(pause), named(tree, "IMG_Play")]
assert len(glyphs) == 3
for state in range(16):
    alpha = [values.get(state, default) for values, default in map(alpha_by_state, glyphs)]
    assert alpha == ([100, 100, 0] if state & 1 else [0, 0, 100])
scroll = named(tree, "SP_Options_P2")
chips, heading, jump, picker, play_album, listing, paging, actions = children(scroll)
assert nav in behaviors(scroll)
assert name(chips).startswith("STACK_Browse") and nav in behaviors(chips)
assert visible_when(chips) == ("GREATER", -32)
assert name(heading) == "PAN_ListHeading" and nav not in behaviors(heading)
assert name(jump).startswith("PAN_JumpAction") and nav in behaviors(jump)
assert visible_when(jump) == ("GREATER_EQUAL", 0)
assert visible_when(children(jump)[0]) == ("LESS", 32)
assert name(picker).startswith("STACK_LetterPicker") and nav in behaviors(picker)
assert visible_when(picker) == ("LESS_EQUAL", -32)
assert name(play_album).startswith("STACK_PlayAlbum") and nav in behaviors(play_album)
assert visible_when(play_album) == ("GREATER_EQUAL", 64)
assert focusable in behaviors(children(play_album)[0])
assert name(listing).startswith("PAN_List") and nav in behaviors(listing)
assert visible_when(listing) == ("GREATER", -32)
assert name(paging).startswith("STACK_Paging") and nav in behaviors(paging)
assert name(actions).startswith("STACK_LibraryActions") and nav in behaviors(actions)
assert len(children(chips)) == 4 and all(focusable in behaviors(c) for c in children(chips))


def keys_on(rows):
    assert all(nav in behaviors(row) for row in rows)
    return [key for row in rows for key in children(row)]


def caption(key):
    return text(kid(named([key], "TXT_Label"), "RawText")).encode("latin1").decode("utf-8")


def selectable_hash(key):
    behavior = behaviors(key)["uiScreenSelectableBehavior"]
    return text(kid(kid(behavior, "ScriptEventOp"), "HashParameter"))


letter_rows = children(picker)[:3]
assert set_focus in behaviors(letter_rows[0])
keys = keys_on(letter_rows)
assert all(focusable in behaviors(key) for key in keys)
assert "".join(map(caption, keys)) == "#ABCDEFGHIJKLMNOPQRSTUVWXYZ"
assert len(set(map(selectable_hash, keys))) == 27

rows = children(listing)[0]
assert name(rows).startswith("STACK_Rows") and not kids(behaviors(rows)[nav], "NavData")
assert len(children(rows)) == 7
assert set_focus in behaviors(children(rows)[0])
for row in children(rows):
    song, queue = children(row)
    assert nav in behaviors(row)
    assert name(song).startswith("BTN_Row") and focusable in behaviors(song)
    assert name(queue).startswith("BTN_Add") and focusable in behaviors(queue)
    assert visible_when(queue) == ("GREATER_EQUAL", 16)
refresh, back, artist_albums_back = children(actions)
assert focusable in behaviors(refresh) and not kids(refresh, "BindingSet")
assert focusable in behaviors(back) and visible_when(back) == ("GREATER_EQUAL", 32)
assert focusable in behaviors(artist_albums_back) and visible_when(artist_albums_back) == ("LESS", 0)

search = named(tree, "SP_Options_P3")
search_edit, _, _, search_list, search_paging = children(search)
assert all(nav in behaviors(c) for c in (search_edit, search_list, search_paging))
assert selectable_hash(children(search_edit)[0]) == "PAGE_4"
keyboard = named(tree, "SP_Options_P4")
_, bank_tabs, first, middle, last, edits, done = children(keyboard)
assert all(nav in behaviors(c) for c in (bank_tabs, first, middle, last, edits, done))
assert [caption(tab) for tab in children(bank_tabs)] == ["A–N", "O–Z", "123"]
assert "".join(map(caption, keys_on(children(first)))) == "ABCDEFGHIJKLMN"
assert "".join(map(caption, keys_on(children(children(middle)[0])))) == "OPQRSTUVWXYZ"
assert "".join(map(caption, keys_on(children(last)))) == "0123456789'-&"
assert visible_when(first) == ("LESS_EQUAL", 143)
assert visible_when(middle) == ("GREATER_EQUAL", 144)
assert visible_when(children(middle)[0]) == ("LESS_EQUAL", 159)
assert visible_when(last) == ("GREATER_EQUAL", 160)
assert selectable_hash(children(done)[0]) == "PAGE_3"

assert not find(tree, lambda n: n[1] == "Name" and text(n).startswith(("PAN_Credits", "IMG_Credit", "TXT_Credit")))
about = named(tree, "SP_Options_P6")
assert [text(node) for node in find([about], lambda n: n[1] == "RawText")] == ["Plexify", "by @LSDMTHC"]
bindings = Counter(text(kid(n, "Path")) for n in find(tree, lambda n: n[1] == "BindingSetup")
                   if "." in text(kid(n, "Path")) and not text(kid(n, "Path")).startswith("^"))
assert max(bindings.values()) <= 32
print("Library, A–Z picker, Search, keyboard navigation, and About credits verified")
