# CS452 Homework 5 - Driversity
Class: CS452-002 \
Name: Mackenzie Wright \
Email: mackenziewright@u.boisestate.edu

## Project Description
This project is a Linux kernel module that provides `/dev/Scanner`, a character device that splits written data into tokens at a configurable set of separator bytes. Each open() gets its own scanner, and the default separators are space, tab, newline, and colon. Calling ioctl(fd, 0, 0) makes the next write() set the separators. Otherwise, write() sets the data to scan. read() returns the number of characters in the next piece of the token, 0 at the end of a token, and -1 at the end of the data.

## Files Description
`ScannerDriver.c` is the kernel module, and `scanner.c/scanner.h` have the scanning code it uses. The files starting with U are the user-space versions and tests I made first (`udriver.c` and `ucompat.c` are a user-space copy of the driver). `KTestDevice.c` tests the real device on the VM, and `scancases.h` has test cases shared by both. `TryScanner.c` is the professor's example, and `transcript.txt` shows everything running on the VM.

## Building and Running
The scanning logic and a user-space model of the driver can be built and tested on any Linux machine with `make utest`, which runs `UTestScanner`, `UTestDriver` and `UTryScanner`. The kernel module itself should only be built and loaded on the course VM: `make` builds `ScannerMod.ko`, `make install` loads it and creates `/dev/Scanner` (using `sudo`), `make try` runs `TryScanner` and checks its output against `tr`, `make ktest` runs the `KTestDevice` tests against the real device, and `make uninstall` unloads it. `make kclean uclean` removes all build files. (The first time you run `make install`, the message `rmmod: ERROR: Module ScannerMod is not currently loaded` is expected and harmless, because it always tries to unload an old copy first.)

## Testing 
I tested everything in user space first, including forcing out-of-memory and bad-buffer errors and checking for leaks with valgrind. Then I ran the same test cases on the real device with make ktest, which also tests multiple instances, threads, fork(), and kernel memory leaks. All the tests pass, and the results are in `transcript.txt`.

## My Experience
This project is different from any others I have done so far. I've never worked with any code that affects the kernel, so it was a different process than I was used to. I first built everything to work within a user space because it's easier to debug than in the kernel space. This made it much easier to transition the functions into usable kernel code. Also to make debugging easier, I included in depth testing with descriptions to ensure edge-cases were covered and the project behaved as expected. This project was difficult because I've never had to do something like this, and I had to run everything through a VM on an OnyxNode. This process was brand-new to me, and it taught me a lot about how the kernel works and behaves the way it does. Thankfully, there wasn't much debugging to do once I transferred my work onto the VM, and it was mainly troubleshooting random issues that occured. Overall, this project taught me a lot and was a good experience for me as a programmer. 

## Known Issues
There are no known issues with this project. 

Note: Writes larger than 1 MiB are rejected with EFBIG, writing empty data produces no tokens, and at the end of the data read() returns -1 with errno set to EPERM. These are intentional design choices.

