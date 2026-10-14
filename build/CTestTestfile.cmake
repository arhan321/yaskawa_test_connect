# CMake generated Testfile for 
# Source directory: /root/ymconnect/HelloYMConnect
# Build directory: /root/ymconnect/HelloYMConnect/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(mock_json_dry_run "/root/ymconnect/HelloYMConnect/build/rms_collector" "--config" "/root/ymconnect/HelloYMConnect/config/collector.conf.example" "--mock" "--once" "--dry-run")
set_tests_properties(mock_json_dry_run PROPERTIES  _BACKTRACE_TRIPLES "/root/ymconnect/HelloYMConnect/CMakeLists.txt;39;add_test;/root/ymconnect/HelloYMConnect/CMakeLists.txt;0;")
