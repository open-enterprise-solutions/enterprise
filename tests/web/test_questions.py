"""The questions the application asks, drawn as the thin client asks them — what a new object is based on, a file to save
or to send — and one the page cannot ask yet, answered as cancelled."""
import unittest

from harness import PageTest, tab

# The questions (ibRequest::ibKind).
CHOICE, FILE, GENERATION, COMPOSER_SETTINGS = 2, 5, 6, 13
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

    def test_generation_is_answered_by_the_one_pressed(self):
        page = self.start({'tabs': [tab()], 'request': generation((11, 'Invoice'), (12, 'Receipt'))})
        page.locator('.choice-list button', has_text='Receipt').click()
        self.assertEqual(self.answered(), [{'Id': 12}])

    def test_generation_ok_takes_the_one_the_keys_stand_on(self):
        page = self.start({'tabs': [tab()], 'request': generation((11, 'Invoice'), (12, 'Receipt'))})
        page.locator('.choice-list button', has_text='Invoice').focus()
        self.press('Ok')
        self.assertEqual(self.answered(), [{'Id': 11}])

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

    def test_a_list_asked_from_a_settings_window_is_picked_by_the_mouse(self):
        page = self.periodicity()
        cell = page.locator('.settings-reference').first
        self.assertEqual(cell.locator('span').first.text_content(), 'Day', 'the author\'s own, as it reads')
        cell.get_by_text('…').click()
        page.locator('.quick-choice button', has_text='Month').click()
        cell.get_by_text('Month').wait_for()
        self.press('OK')
        page.wait_for_function("window.fake.calls.some((call) => call.params?.Response?.Settings !== undefined)")
        kept = next(answer for answer in self.answered() if 'Settings' in answer)['Settings']['NodeChildren'][0]
        self.assertEqual(kept['Value'], {'t': ENUMERATION, 'v': 9, 'Presentation': 'Month'})

    def test_escape_dismisses_the_list_and_not_the_window_under_it(self):
        page = self.periodicity()
        page.locator('.settings-reference').first.get_by_text('…').click()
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
