from email.message import EmailMessage

from . import settings


def message(invoice):
    config = settings.load()
    mail = EmailMessage()
    mail["From"] = config["SMTP_USER"] + "@" + config["SMTP_HOST"]
    mail["To"] = invoice["customer"]
    mail["Subject"] = "Invoice %s" % invoice["number"]
    mail.set_content("Please pay %.2f EUR within 14 days." % invoice["total"])
    return mail
