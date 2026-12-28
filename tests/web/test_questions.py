"""The questions the application asks, drawn as the thin client asks them — what a new object is based on, a file to save
or to send — and one the page cannot ask yet, answered as cancelled."""
import unittest

from harness import PageTest, tab

# The questions (ibRequest::ibKind).
MESSAGE, CHOICE, FILE, GENERATION, COMPOSER_SETTINGS, ERROR, TYPE_SELECTOR = 1, 2, 5, 6, 13, 14, 21
# A type of the server's the page does not know: TurnoverPeriodicity's.
ENUMERATION = '391801250150537952'


def generation(*items):
    return {'Id': 50, 'Kind': GENERATION, 'NodeChildren': [{'Id': id, 'Caption': caption} for id, caption in items]}


class Questions(PageTest):
    def answered(self):
        """What each question was answered."""
        self.page.wait_for_function("window.fake.calls.some((call) => call.method === 'respond')")
        return self.page.evaluate(
            "window.fake.calls.filter((call) => call.method === 'respond').map((call) => call.params.Response)")

    def press(self, caption):
        self.page.locator('wa-dialog wa-button', has_text=caption).click()

    def line(self, text):
        return self.page.locator('.list-dialog .tabulator-row', has_text=text)

    def test_a_scripts_failure_is_answered_three_ways(self):
        for act, caption in ((1, 'Close window'), (2, 'Go to Application Studio'), (3, 'Close program')):
            page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': ERROR, 'Text': '{Module(3)}: division by zero'}})
            page.locator('.error-window .text', has_text='division by zero').wait_for()
            self.press(caption)
            self.assertEqual(self.answered(), [{'Act': act}])
            self.context.close()

    def test_a_message_keeps_its_lines_and_with_no_caption_wears_the_programs(self):
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': MESSAGE, 'Text': 'Post it now?\nYes: at this moment.', 'Style': 0x404}})
        text = page.locator('wa-dialog .text')
        text.wait_for()
        self.assertEqual(text.evaluate("(one) => getComputedStyle(one).whiteSpace"), 'pre-line')
        self.assertEqual(text.evaluate("(one) => getComputedStyle(one, '::before').content"), '"?"')
        self.assertEqual(page.locator('wa-dialog').evaluate('(one) => one.label'), page.locator('.client-window header h1').text_content())

    def test_generation_is_answered_by_the_one_pressed(self):
        self.start({'tabs': [tab()], 'request': generation((11, 'Invoice'), (12, 'Receipt'))})
        self.line('Receipt').click()
        self.assertEqual(self.answered(), [{'Id': 12}])

    def test_generation_ok_with_none_picked_names_none(self):
        self.start({'tabs': [tab()], 'request': generation((11, 'Invoice'), (12, 'Receipt'))})
        self.line('Invoice').wait_for()
        self.press('Ok')
        self.assertEqual(self.answered(), [{}])

    def choice(self, **extra):
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': CHOICE, 'Caption': 'Pick', 'NodeChildren': [
            {'Id': 1, 'Caption': 'Day'}, {'Id': 2, 'Caption': 'Month', 'Selected': True}, {'Id': 3, 'Caption': 'Year'}], **extra}})
        self.line('Year').wait_for()
        return page

    def test_one_of_a_list_begins_on_the_one_selected_and_ok_takes_it(self):
        page = self.choice()
        page.wait_for_function("document.querySelector('.list-dialog .current-row')?.textContent.includes('Month')")
        self.press('OK')
        self.assertEqual(self.answered(), [{'Id': 2}])

    def test_one_of_a_list_is_taken_by_a_double_click(self):
        self.choice()
        self.line('Year').dblclick()
        self.assertEqual(self.answered(), [{'Id': 3}])

    def test_a_type_is_ticked_under_its_family_one_unless_several_are_allowed(self):
        number, family, goods = '104754294576172486', str(0x11 << 56), str(0x11 << 56 | 5)
        page = self.start({'tabs': [tab()], 'request': {
            'Id': 50, 'Kind': TYPE_SELECTOR, 'Value': {'Types': [{'TypeId': number}]}, 'Classes': {'NodeChildren': [
                {'Type': number, 'Name': 'Number'}, {'Type': family, 'Name': 'CatalogRef'}, {'Type': goods, 'Name': 'CatalogRef.Goods'}]}}})
        line = lambda text: page.locator('.type-selector .tabulator-row').filter(has=page.get_by_text(text, exact=True))
        line('CatalogRef.Goods').wait_for()
        self.assertEqual(self.rows_text('.type-selector'), ['Number', '▾CatalogRef', 'CatalogRef.Goods'])
        line('CatalogRef.Goods').locator('input').click()
        page.wait_for_function("document.querySelectorAll('.type-selector .tabulator-row input:checked').length === 1")
        self.press('OK')
        self.assertEqual(self.answered()[0]['Value']['Types'], [{'TypeId': goods}])

    def test_several_of_a_list_are_ticked(self):
        self.choice(Multiple=True)
        self.line('Year').locator('input').click()
        self.press('OK')
        self.assertEqual(self.answered(), [{'Ids': [2, 3]}])

    def test_generation_cancelled_names_none(self):
        self.start({'tabs': [tab()], 'request': generation((11, 'Invoice'))})
        self.press('Cancel')
        self.assertEqual(self.answered(), [{}])

    def periodicity(self):
        """A report's settings, its reader's one parameter on the page: the author's Day, and a list to pick another."""
        day, month = ({'t': ENUMERATION, 'v': member} for member in (6, 9))
        page = self.start({'tabs': [tab()], 'request': {
            'Id': 50, 'Kind': COMPOSER_SETTINGS, 'Fields': {}, 'References': {}, 'Settings': {},
            'Composition': {'NodeChildren': [{'NodeType': 'CompositionParameter', 'Name': 'By', 'ForUser': 1,
                                              'Value': {**day, 'Presentation': 'Day'},
                                              'Type': {'Types': [{'TypeId': ENUMERATION}]}}]}},
            'quickChoice': {'Kind': CHOICE, 'Quick': True, 'NodeChildren': [
                {'Id': 1, 'Caption': 'Day', 'Value': day, 'Selected': True}, {'Id': 2, 'Caption': 'Month', 'Value': month}]}})
        page.locator('wa-tab', has_text='Parameters').click()
        return page

    def choose_in(self, cell):
        """A cell of a settings table opened, and its Select button pressed."""
        cell.dblclick()
        self.page.locator('.cell-editor button[aria-label="Select"]').click()

    def test_a_list_asked_from_a_settings_window_is_picked_by_the_mouse(self):
        page = self.periodicity()
        cell = page.locator('wa-tab-panel[active] .tabulator-row [data-column="2"]').first
        self.assertEqual(cell.text_content(), 'Day', 'the author\'s own, as it reads')
        self.choose_in(cell)
        page.locator('.quick-choice button', has_text='Month').click()
        page.locator('wa-tab-panel[active] .tabulator-row', has_text='Month').wait_for()
        self.press('OK')
        page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Settings !== undefined)")
        kept = next(answer for answer in self.answered() if 'Settings' in answer)['Settings']['NodeChildren'][0]
        self.assertEqual(kept['Value'], {'t': ENUMERATION, 'v': 9, 'Presentation': 'Month'})

    def test_escape_dismisses_the_list_and_not_the_window_under_it(self):
        page = self.periodicity()
        self.choose_in(page.locator('wa-tab-panel[active] .tabulator-row [data-column="2"]').first)
        page.locator('.quick-choice').wait_for()
        page.keyboard.press('Escape')
        page.locator('.quick-choice').wait_for(state='detached')
        self.assertEqual(self.answered()[-1], {})
        self.assertTrue(page.locator('wa-dialog[open]').count(), 'the settings stay')

    def test_a_question_the_page_cannot_ask_is_answered_as_cancelled(self):
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': 99}})
        page.get_by_text('Not in the browser yet').wait_for()
        self.press('OK')
        self.assertEqual(self.answered(), [{}])

    def test_a_file_of_the_server_s_is_saved_where_the_person_keeps_it(self):
        def no_save_picker(page):
            # The browser's own download, not its save dialog, which a test cannot answer.
            page.add_init_script("Object.defineProperty(window, 'showSaveFilePicker', { value: undefined })")
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': FILE, 'File': 'tmp7', 'Name': 'report.txt'},
                           'files': {'tmp7': {'name': 'report.txt', 'bytes': list(b'figures')}}}, before=no_save_picker)
        page.get_by_text('report.txt').wait_for()
        with page.expect_download() as download:
            self.press('Save')
        self.assertEqual(download.value.suggested_filename, 'report.txt')
        with open(download.value.path(), 'rb') as saved:
            self.assertEqual(saved.read(), b'figures')
        self.assertEqual(self.answered(), [{'Done': True}])

    def test_the_place_is_asked_before_the_file_is_made_and_the_file_is_taken_there(self):
        # The studio's Save database file: the place first (Name alone), the unload made, then taken to that place
        # (File and the Place answered) — no second dialog.
        def no_save_picker(page):
            page.add_init_script("Object.defineProperty(window, 'showSaveFilePicker', { value: undefined })")
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': FILE, 'Name': 'database.osv'},
                           'thenRequest': {'Kind': FILE, 'File': 'tmp7'},
                           'files': {'tmp7': {'name': 'database.osv', 'bytes': list(b'unload')}}}, before=no_save_picker)
        page.get_by_text('database.osv').wait_for()
        with page.expect_download() as download:
            self.press('Save')
        self.assertEqual(download.value.suggested_filename, 'database.osv')
        with open(download.value.path(), 'rb') as saved:
            self.assertEqual(saved.read(), b'unload')
        page.wait_for_function("window.fake.calls.filter((call) => call.method === 'respond').length === 2")
        self.assertEqual(self.answered(), [{'Place': '1'}, {'Done': True}])

    def test_a_file_of_the_person_s_goes_up_and_is_answered_by_its_id(self):
        page = self.start({'tabs': [tab()], 'request': {'Id': 50, 'Kind': FILE, 'NodeChildren': [
            {'Title': 'Text', 'Mask': '*.txt'}]}})
        page.get_by_text('Text (*.txt)').wait_for()
        self.assertEqual(page.locator('wa-dialog .file-choice input').get_attribute('accept'), '.txt')
        page.locator('wa-dialog .file-choice input').set_input_files(
            {'name': 'notes.txt', 'mimeType': 'text/plain', 'buffer': b'hello'})
        self.press('OK')
        self.assertEqual(self.answered(), [{'File': 'upload1'}])
        sent = page.evaluate("""window.fake.calls.filter((call) => call.method === 'upload')
            .map((call) => [call.params.Name, Array.from(call.params.Data)])""")
        self.assertEqual(sent, [['notes.txt', list(b'hello')]])


class Files(PageTest):
    def test_file_open_sends_the_file_and_opens_it_there(self):
        page = self.start({'tabs': [tab()], 'templates': [{'Title': 'Text', 'Extension': 'txt', 'Mask': '*.txt'}]})
        with page.expect_file_chooser() as chooser:
            self.menu_item('File', 'Open...').click()
        chooser.value.set_files({'name': 'notes.txt', 'mimeType': 'text/plain', 'buffer': b'hello'})
        page.wait_for_function("window.fake.calls.some((call) => call.method === 'open')")
        opened = page.evaluate("window.fake.calls.filter((call) => call.method === 'open').map((call) => call.params.File)")
        self.assertEqual(opened, ['upload1'])

    def test_masks_become_what_the_browser_s_file_input_takes(self):
        page = self.start({'tabs': [tab()]})
        accepted = page.evaluate("""import('/pub/src/window/files.js').then(({ acceptOf }) =>
            [acceptOf(['*.xlsx;*.xls', '*.txt']), acceptOf(['*.txt', '*.*'])])""")
        self.assertEqual(accepted, ['.xlsx,.xls,.txt', ''])


if __name__ == '__main__':
    unittest.main()
