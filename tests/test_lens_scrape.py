import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
from lens_scrape import best_captures, index_rows, lens_code, name_list, page_info

CODE = '9611ecd5ea1142068ba9f69f9adbbff2'


def page(info):
    data = {'props': {'pageProps': {'lensDisplayInfo': info}}}
    return '<html><script id="__NEXT_DATA__" type="application/json">' + json.dumps(data) + '</script></html>'


class LensScrapeTest(unittest.TestCase):
    def test_only_lens_pages_have_a_code(self):
        self.assertEqual(lens_code('https://lens.snapchat.com/' + CODE.upper() + '?share_id=x&locale=en-US'), CODE)
        self.assertIsNone(lens_code('https://lens.snapchat.com/'))
        self.assertIsNone(lens_code('https://lens.snapchat.com/' + CODE + '/preview/twitter.png'))
        self.assertIsNone(lens_code('https://example.com/' + CODE))
        self.assertIsNone(lens_code('https://lens.snapchat.com/' + CODE[:-1]))

    def test_index_rows_skip_what_is_not_a_capture_of_a_lens(self):
        text = (f'20220703234855 https://lens.snapchat.com/{CODE} 9272\n'
                '20210806011812 https://lens.snapchat.com/ 12988\n'
                'garbage line\n'
                f'2022 https://lens.snapchat.com/{CODE} 10\n')
        self.assertEqual(index_rows(text), [(CODE, '20220703234855', 9272)])

    def test_the_largest_capture_is_kept_then_the_latest(self):
        rows = [(CODE, '20210101000000', 4000), (CODE, '20220101000000', 9000), (CODE, '20230101000000', 9000)]
        self.assertEqual(best_captures(rows), {CODE: ('20230101000000', 9000)})

    def test_page_with_a_signed_package(self):
        info = page_info(page({'scannableUuid': CODE, 'lensName': 'Sketchy Eyes', 'lensCreatorDisplayName': 'P',
                               'lensResource': {'archiveLink': 'https://bolt-gcdn.sc-cdn.net/3/abc?bo=x', 'signature': 'MGQ=',
                                                'checkSum': 'A' * 64, 'lastUpdated': 5}}), CODE)
        self.assertEqual((info['name'], info['creator'], info['package'], info['updated']), ('Sketchy Eyes', 'P', True, 5))

    def test_page_without_a_usable_package(self):
        self.assertFalse(page_info(page({'scannableUuid': CODE, 'lensName': 'X'}), CODE)['package'])
        elsewhere = {'scannableUuid': CODE, 'lensResource': {'archiveLink': 'https://example.com/a', 'signature': 's', 'checkSum': 'A' * 64}}
        self.assertFalse(page_info(page(elsewhere), CODE)['package'])
        unsigned = {'scannableUuid': CODE, 'lensResource': {'archiveLink': 'https://bolt-gcdn.sc-cdn.net/3/a', 'checkSum': 'A' * 64}}
        self.assertFalse(page_info(page(unsigned), CODE)['package'])

    def test_the_name_list_is_sorted_and_leaves_out_what_cannot_be_imported(self):
        described = {'a' * 32: {'code': 'a' * 32, 'name': 'zebra', 'creator': 'Z', 'package': True},
                     'b' * 32: {'code': 'b' * 32, 'name': 'Apple', 'creator': 'A', 'package': True},
                     'c' * 32: {'code': 'c' * 32, 'name': 'Mango', 'creator': 'M', 'package': False},
                     'd' * 32: {'code': 'd' * 32, 'name': '', 'creator': '', 'package': True}}
        lines = name_list(described)
        self.assertTrue(lines[0].startswith('NAME'))
        self.assertEqual([line.split()[0] for line in lines[1:]], ['(no', 'Apple', 'zebra'])
        self.assertTrue(lines[2].endswith('b' * 32))
        self.assertFalse(any('Mango' in line for line in lines))

    def test_another_lens_or_no_data_is_no_page(self):
        self.assertIsNone(page_info(page({'scannableUuid': 'f' * 32, 'lensName': 'Other'}), CODE))
        self.assertIsNone(page_info('<html>not found</html>', CODE))
        self.assertIsNone(page_info('<script id="__NEXT_DATA__">{broken</script>', CODE))


if __name__ == '__main__':
    unittest.main()
