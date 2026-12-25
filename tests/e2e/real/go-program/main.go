// Uses files and starts itself again, without the C library where Go avoids it.
package main

import "os"

func must(err error) {
	if err != nil {
		panic(err)
	}
}

func main() {
	if len(os.Args) > 1 {
		must(os.WriteFile(os.Args[1], nil, 0o666))
		os.Exit(3)
	}
	data, err := os.ReadFile("input.txt")
	must(err)
	must(os.WriteFile("output.txt", data, 0o666))
	must(os.Rename("output.txt", "renamed.txt"))
	if _, err := os.Stat("missing.txt"); err == nil {
		panic("missing.txt exists")
	}
	self, err := os.Executable()
	must(err)
	files := []*os.File{os.Stdin, os.Stdout, os.Stderr}
	child, err := os.StartProcess(self, []string{self, "from-child.txt"}, &os.ProcAttr{Files: files})
	must(err)
	state, err := child.Wait()
	must(err)
	if state.ExitCode() != 3 {
		panic("the child failed")
	}
	must(os.Remove("from-child.txt"))
}
