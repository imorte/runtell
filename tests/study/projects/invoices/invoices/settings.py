"""Settings come from the environment, and from .env in the project if there is one."""
import os


def load(path=".env"):
    values = dict(os.environ)
    if os.path.exists(path):
        with open(path, encoding="utf-8") as lines:
            for line in lines:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    name, value = line.split("=", 1)
                    values.setdefault(name.strip(), value.strip())
    return values
