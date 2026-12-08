#!/bin/bash
# Tells fppd this is a C++ plugin (libfpp-HinksPixSync.so).
for var in "$@"; do
    case $var in
        -l|--list)
            echo "c++"
            exit 0
            ;;
    esac
done
