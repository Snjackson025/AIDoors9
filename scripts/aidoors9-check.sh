#!/bin/sh
# AIDoors9 local check: build the full project (all .cpp files, as the
# .vcxproj does) with g++ -std=c++17 and run scripted smoke tests.
set -eu
cd "$(dirname "$0")/.."

# The Doorkeeper character writes its memory file in the working
# directory; remove it before and after so checks start clean.
rm -f aidoors9_character_memory.txt
trap 'rm -f aidoors9_character_memory.txt' EXIT

g++ -std=c++17 -Wall -Wextra -o /tmp/aidoors9_check_build \
  AtomicStigmergyField.cpp Door.cpp DoorsAI9.cpp Padded.cpp \
  PSOEngine.cpp ThreadPool.cpp Vector7D.cpp WorkStealingQueue.cpp

printf 'create test1 16\nlist\nbifurcate test1 test2\nlist\ndestroy test1\nlist\nquit\n' \
  | timeout 20 /tmp/aidoors9_check_build > /tmp/aidoors9_check_run.log

grep -q "AIDoors Hardened Core" /tmp/aidoors9_check_run.log
grep -q "ACTIVE DOORS" /tmp/aidoors9_check_run.log
grep -q "test1" /tmp/aidoors9_check_run.log
grep -q "test2" /tmp/aidoors9_check_run.log

echo "AIDoors9 check: PASS"

# --- Doorkeeper character: run 1 remembers, run 2 recalls ---
printf 'talk\nmy name is Saul\nremember the doors should run fast\nbye\nquit\n' \
  | timeout 20 /tmp/aidoors9_check_build > /tmp/aidoors9_character_run1.log

grep -q "Nice to meet you, Saul" /tmp/aidoors9_character_run1.log
grep -q "Remembered: the doors should run fast" /tmp/aidoors9_character_run1.log

printf 'talk\nwhat is my name\nwhat do you remember\nwhat time is it\ncreate chatdoor 16\nlist\nhow many doors\nis PSO better than gradient descent\nwhat will the stock market do tomorrow\nforget the doors should run fast\nwhat do you remember\nbye\nquit\n' \
  | timeout 20 /tmp/aidoors9_check_build > /tmp/aidoors9_character_run2.log

grep -q "Your name is Saul" /tmp/aidoors9_character_run2.log
grep -q "the doors should run fast" /tmp/aidoors9_character_run2.log
grep -q "The local time here is 20" /tmp/aidoors9_character_run2.log
grep -q "Created door 'chatdoor' (swarm 16)" /tmp/aidoors9_character_run2.log
grep -q "chatdoor" /tmp/aidoors9_character_run2.log
grep -q "There is 1 door running right now" /tmp/aidoors9_character_run2.log
grep -q "local minima" /tmp/aidoors9_character_run2.log
grep -q "I do not know that yet. I will not guess." /tmp/aidoors9_character_run2.log
grep -q "Forgot 1 fact" /tmp/aidoors9_character_run2.log
grep -q "I have not remembered any facts yet" /tmp/aidoors9_character_run2.log

echo "Doorkeeper character check: PASS (11 character checks)"
