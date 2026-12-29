"""A button as a tile - the picture large over the caption and a note under them, filling its cell: what a panel for
a finger is made of."""
import struct
import unittest
import zlib

from harness import PageTest, table
from test_printing import sheet_tab

# What a control shows (ibState::ibRepresentation), where a button's picture stands (ibProperty::ibPictureLocation) and
# how it is drawn (ibProperty::ibButtonView).
BOTH = 3
AUTO, RIGHT, TILE = 0, 2, 3
HYPERLINK = 1
# The axes a control takes the room along, as the server decides them (its State's Stretch, wx's numbers): the width
# there is, both.
WIDTH, ROOM = 4, 12
# A layout's Grouping (ibProtocol::ibForm::ibLayoutGrouping): cells of one size.
GRID = 3
# The events a button sends (ibProtocol::ibEvent::ibKind): a command of its group picked by its Id, a plain press.
COMMAND, PRESS = 2, 3
# A bar's entry that holds others (ibProtocol::ibForm::ibCommandBar::ibKind).
GROUP = 2


def png():
    """One PNG of one grey pixel, made here: the page is handed bytes, not a file."""
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
    header = struct.pack('>IIBBBBB', 1, 1, 8, 0, 0, 0, 0)
    return list(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(b'\x00\x80')) + chunk(b'IEND', b''))


def placed(control, stretch=ROOM):
    """A control at its place in the layout above - the axes it takes there, as the server decides and writes them: the
    width and the height there is unless said otherwise (a grid keeps its own height, its tiles fill their cells)."""
    return {**control, 'State': {**control.get('State', {}), 'Stretch': stretch}}


def button(button_id, caption, location, note=None, picture=None, members=None, view=None):
    state = {'Caption': caption, 'Representation': BOTH, 'Visible': True, 'Enabled': True}
    if members is not None:
        state['Members'] = {'NodeChildren': [{'Caption': name, 'Id': place, 'Picture': picture} for place, name in enumerate(members)]}
    if note is not None:
        state['Note'] = note
    if picture is not None:
        state['Picture'] = picture
    control = {'NodeType': 'Button', 'ControlId': button_id, 'PictureLocation': location, 'State': state}
    if view is not None:
        control['View'] = view
    return control


def scenario(**extra):
    grid = {'NodeType': 'Layout', 'Grouping': GRID, 'ControlId': 701, 'Cols': 2, 'NodeChildren': [
        placed(button(710, 'Tea', TILE, note='12 pcs', picture='7')),
        placed(button(711, 'Coffee of a long name that wraps', TILE, picture='7')),
        placed(button(712, 'Plain', AUTO, picture='7')),
        placed(button(713, 'Note elsewhere', RIGHT, note='not shown', picture='7')),
    ]}
    return {'tabs': [{'title': 'Panel', 'controls': [placed(grid, WIDTH)], 'table': table()}],
            'pictures': [{'id': 7, 'png': png()}], **extra}


# The height of a button's own face - the part inside the element, which is what fills the tile.
FACE_HEIGHT = "(button) => button.shadowRoot.querySelector('[part~=base]').getBoundingClientRect().height"


class ATile(PageTest):
    def test_stacks_the_picture_the_caption_and_the_note_and_takes_no_small_size(self):
        page = self.start(scenario())
        tiles = page.locator('oes-button.tile')
        self.assertEqual(tiles.count(), 2)
        tea = tiles.first
        self.assertEqual(tea.locator('.tile-caption').inner_text(), 'Tea')
        self.assertEqual(tea.locator('.tile-note').inner_text(), '12 pcs')
        self.assertEqual(tea.locator('img').count(), 1)
        self.assertNotEqual(tea.locator('wa-button').get_attribute('size'), 's')   # the button's own default, not the bar's small
        # The second tile has no note, and no empty line for one.
        self.assertEqual(tiles.nth(1).locator('.tile-note').count(), 0)
        # A plain button is what it was: small, its picture before its text - and a note it was given is not shown.
        plain = page.locator('oes-button:not(.tile)')
        self.assertEqual(plain.count(), 2)
        self.assertEqual(plain.first.locator('wa-button').get_attribute('size'), 's')
        self.assertEqual(plain.first.locator('img[slot=start]').count(), 1)
        # …and one whose picture is asked for on the right has it after its text.
        self.assertEqual(plain.nth(1).locator('img[slot=end]').count(), 1)
        self.assertEqual(page.locator('oes-button:not(.tile) .tile-note').count(), 0)
        self.assertNotIn('not shown', page.locator('oes-button').nth(3).inner_text())

    def test_draws_its_picture_large_and_a_plain_buttons_small(self):
        page = self.start(scenario())
        page.wait_for_selector('oes-button.tile img')
        tile_width = page.locator('oes-button.tile img').first.evaluate('(img) => img.getBoundingClientRect().width')
        plain_width = page.locator('oes-button:not(.tile) img').first.evaluate('(img) => img.getBoundingClientRect().width')
        self.assertEqual(plain_width, 16)
        self.assertGreaterEqual(tile_width, 32)

    def test_is_pressed_as_a_button_is(self):
        page = self.start(scenario())
        page.locator('oes-button.tile wa-button').first.click()
        page.wait_for_function('window.fake.events(3).length === 1')
        self.assertEqual(self.sent(PRESS)[0]['Control'], 710)

    def test_shows_the_note_the_server_changes_it_to(self):
        # The press is answered with the same button, its note alone changed - as a handler counting stock would.
        page = self.start(scenario(onPress={'710': {'Note': '11 pcs'}}))
        page.locator('oes-button.tile wa-button').first.click()
        page.wait_for_function("document.querySelector('oes-button.tile .tile-note')?.textContent === '11 pcs'")


class AGroupTile(PageTest):
    """A tile bound to a group of commands: it fills its cell as any tile, and opens the group's commands."""

    def scenario(self):
        grid = {'NodeType': 'Layout', 'Grouping': GRID, 'ControlId': 701, 'Cols': 2, 'NodeChildren': [
            placed(button(710, 'Drinks', TILE, note='3 kinds', picture='7', members=['Tea', 'Coffee', 'Juice'])),
            placed(button(711, 'Tea', TILE, picture='7')),
        ]}
        return {'tabs': [{'title': 'Panel', 'controls': [placed(grid, WIDTH)], 'table': table()}],
                'pictures': [{'id': 7, 'png': png()}]}

    def test_fills_its_cell_as_a_plain_tile_does(self):
        page = self.start(self.scenario())
        page.wait_for_selector('oes-button.tile wa-dropdown')
        cells = page.locator('oes-layout[grouping="grid"] > [data-control]').evaluate_all('(cells) => cells.map((cell) => cell.getBoundingClientRect().height)')
        faces = page.locator('oes-button.tile wa-button').evaluate_all(f'(buttons) => buttons.map({FACE_HEIGHT})')
        self.assertLess(abs(faces[0] - faces[1]), 1, faces)
        self.assertLess(abs(faces[0] - cells[0]), 2, (faces, cells))
        group = page.locator('oes-button.tile').first
        self.assertEqual(group.locator('.tile-note').inner_text(), '3 kinds')

    def test_opens_its_commands_and_sends_the_one_picked(self):
        page = self.start(self.scenario())
        page.locator('oes-button.tile wa-dropdown wa-button').first.click()
        page.locator('wa-dropdown-item', has_text='Coffee').click()
        page.wait_for_function('window.fake.events(2).length === 1')
        picked = self.sent(COMMAND)[0]
        self.assertEqual(picked['Control'], 710)
        self.assertEqual(picked['Args']['Id'], 1)


class AGroupsPictures(PageTest):
    """A group's commands wear their pictures in its menu, a button's group and a bar's alike, to any depth - as the thin
    client's do (Max, 2026-12-29: "the web does not see the pictures")."""
    WORN = """(items) => items.map((item) => [[...item.childNodes].filter((one) => one.nodeType === 3).map((one) => one.data).join(''),
        item.querySelector(':scope > img[slot="icon"]')?.src.startsWith('blob:') ?? false])"""

    def test_a_buttons_group_shows_them(self):
        page = self.start(AGroupTile().scenario())
        page.wait_for_selector('oes-button.tile wa-dropdown-item img', state='attached')
        self.assertEqual(page.locator('oes-button.tile wa-dropdown-item').evaluate_all(self.WORN),
                         [['Tea', True], ['Coffee', True], ['Juice', True]])

    def test_a_bars_group_shows_them_to_any_depth(self):
        more = {'Kind': GROUP, 'Caption': 'More', 'NodeChildren': [{'Id': 3, 'Caption': 'Order', 'Picture': '7'}]}
        bar = {'NodeChildren': [{'Kind': GROUP, 'Caption': 'Create', 'NodeChildren': [
            {'Id': 1, 'Caption': 'Invoice', 'Picture': '7'}, {'Id': 2, 'Caption': 'Bare'}, more]}]}
        page = self.start({'tabs': [sheet_tab(CommandBar=bar)], 'pictures': [{'id': 7, 'png': png()}]})
        page.wait_for_selector('oes-spreadsheet wa-dropdown-item img', state='attached')
        self.assertEqual(page.locator('oes-spreadsheet wa-dropdown:not(.overflow) wa-dropdown-item').evaluate_all(self.WORN),
                         [['Invoice', True], ['Bare', False], ['More', False], ['Order', True]])


class AHyperlink(PageTest):
    """The same button with no face and no frame, its caption underlined - pressed the same way."""

    def scenario(self):
        grid = {'NodeType': 'Layout', 'Grouping': GRID, 'ControlId': 701, 'Cols': 1, 'NodeChildren': [
            placed(button(710, 'Stock', AUTO, picture='7', view=HYPERLINK)),
        ]}
        return {'tabs': [{'title': 'Panel', 'controls': [placed(grid, WIDTH)], 'table': table()}],
                'pictures': [{'id': 7, 'png': png()}]}

    def test_is_drawn_plain_and_underlined_and_pressed_as_a_button_is(self):
        page = self.start(self.scenario())
        link = page.locator('oes-button.hyperlink wa-button')
        self.assertEqual(link.get_attribute('appearance'), 'plain')
        self.assertEqual(link.locator('img[slot=start]').count(), 1)
        underline = link.evaluate("(button) => getComputedStyle(button.shadowRoot.querySelector('[part~=base]')).textDecorationLine")
        self.assertEqual(underline, 'underline')
        link.click()
        page.wait_for_function('window.fake.events(3).length === 1')
        self.assertEqual(self.sent(PRESS)[0]['Control'], 710)


if __name__ == '__main__':
    unittest.main()
