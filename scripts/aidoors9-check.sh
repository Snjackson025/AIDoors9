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

# --- Best-position regression test (Dec 7, 2026 fix) ---
# updateGlobalBest used to set the fitness by CAS but never store the
# position, so the status line always showed Pos [0.00, 0.00] while Best
# improved. A converged swarm legitimately sits at 0, so the failure is
# specifically: position exactly 0,0 while the fitness is NOT 0.
status_line=$(grep "Best:" /tmp/aidoors9_check_run.log | head -1)
best_value=$(printf '%s' "$status_line" | sed -n 's/.*Best: *\([0-9.]*\).*/\1/p')
pos_value=$(printf '%s' "$status_line" | sed -n 's/.*Pos: \[\([^]]*\)\.\.\..*/\1/p')
if [ "$pos_value" = "0.00, 0.00" ] && [ "$best_value" != "0.000000" ]; then
  echo "FAIL: best position was never stored (Pos $pos_value with Best $best_value)"
  exit 1
fi
echo "Best-position check: PASS (Best $best_value at [$pos_value])"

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
