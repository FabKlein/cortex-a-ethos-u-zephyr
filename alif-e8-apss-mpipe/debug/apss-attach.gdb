# cppdbg uses launch mode to own J-Link and the custom setup for this MRAM
# attach. Its Stop request calls the CLI command "kill". Killing this remote
# inferior makes J-Link reset the CPU without the SE/BL32 boot sequence.
# Disable this session's breakpoints before starting the CPU, then disconnect.
# The explicit go is needed: detach alone left this probe/target halted.
# This command override exists only in this attach session's GDB process.
define kill
    disable breakpoints
    monitor go
    detach
end
