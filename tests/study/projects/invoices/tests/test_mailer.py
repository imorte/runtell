import unittest

from invoices import mailer


class MailerTest(unittest.TestCase):
    def test_message(self):
        mail = mailer.message({"customer": "anna@example.com", "number": "2027-0001", "total": 120})
        self.assertEqual(mail["Subject"], "Invoice 2027-0001")
        self.assertIn("120.00 EUR", mail.get_content())
        self.assertTrue(mail["From"].endswith("@mail.example.com"))


if __name__ == "__main__":
    unittest.main()
