#pragma once

// PGMP v3 end-to-end PvP scenarios (P1..P7) over real loopback TCP sockets.
bool run_pvp_scenario_p1(int iterations = 1);
bool run_pvp_scenario_p2(int iterations = 1);
bool run_pvp_scenario_p3(int iterations = 1);
bool run_pvp_scenario_p4(int iterations = 1);
bool run_pvp_scenario_p5(int iterations = 1);
bool run_pvp_scenario_p6(int iterations = 1);
bool run_pvp_scenario_p7(int iterations = 1);
void run_pvp_e2e_tests();
