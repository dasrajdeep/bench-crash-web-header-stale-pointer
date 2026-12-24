set pagination off
set use-coredump-filter on

catch signal SIGABRT
commands
  silent
  generate-core-file /dumps/webscanrepro.core
  quit 0
end

run
