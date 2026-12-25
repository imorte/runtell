import os
import subprocess
import sys

with open("input.txt") as source, open("output.txt", "w") as target:
    target.write(source.read())
os.mkdir("made")
os.rename("output.txt", "made/output.txt")
try:
    open("missing.txt")
except FileNotFoundError:
    pass
print(sorted(os.listdir("made")))
sys.stdout.flush()
subprocess.run([sys.executable, "-S", "-c", "open('from-child.txt', 'w')"], check=True)
os.remove("from-child.txt")
