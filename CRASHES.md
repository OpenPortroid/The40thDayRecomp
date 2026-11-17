# Crashes and failures of the automated playthrough

Written by `tools/playthrough.py`. A crash report's text and dump are in `work/run` under the name given.

Crash reports before this log, by place (2026-10-24 to 2026-11-01):

| Place | Reports | Note |
|---|---|---|
| `exe+3B22C85`, C0000005 write at 100000000 | 18 | the most common; often at the start of 01_012 |
| `exe+242DF0`, C0000005 | 4 | last on 2026-10-25 |
| `exe+1E125DB`, `exe+2D7365E`, `exe+36454BB` (on loading 06_01), C0000005 | 1 each | |
| `exe+F0A9408A` E0A02CA5; `exe+2C893AF40` 80000003 | 1 each | |

"does not pass" rows up to 2026-11-02 14:06 were the bot's own faults, fixed since.

Bugs of the game found on the way:

- Skipping a cutscene could leave the player with no controls for good (02_032, Focus_cam_Murray): a jump to a matinee's end passes over its event tracks, and that one gives the controls back. Fixed in `port/src/cutscene_skip.cpp`: the event tracks fire on the skip's jump. This changes every skipped matinee, so a skip now does what the scene's events do.
- `exe+3B22B09`, C0000005 read at 100006E6C, twice at the start of 02_021; not fixed, the retry passes.

| When | Checkpoint | What | Details |
|---|---|---|---|
| 2026-11-02 09:38 | 01_031 | does not pass (exit 1) | no progress: pos (13 -2318 424) seg 14/15 off inf target (6293 5122) yaw 42 err 8 deg, to end 9744; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 09:47 | 01_01 | crash | crash_20261102_094749.txt, `exception C0000005 at 00007FF7BAB12C85 (exe+3B22C85) p0=1 p1=100000000`, `guest thread 00000006 '': lr 8276389C 823FC01C 82964A1C 82926B78 82926E94 8298627C 82761A60` |
| 2026-11-02 09:50 | 01_01 | does not pass (exit 1) | no progress: pos (870 6136 413) seg 12/25 off 22 target (891 6123) yaw -41 err 9 deg, to end 773; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 09:56 | 01_01 | does not pass (exit 1) | no progress: pos (969 6514 313) seg 9/25 off 23 target (945 6535) yaw 130 err 8 deg, to end 532; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 10:00 | 01_01 | does not pass (exit 1) | no progress: pos (1400 6476 303) seg 20/25 off 27 target (1432 6534) yaw 55 err 6 deg, to end 149; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 10:03 | 01_01 | does not pass (exit 1) | no progress: pos (882 6076 413) seg 12/26 off 48 target (949 6139) yaw 35 err 8 deg, to end 800; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 10:09 | 01_01 | does not pass (exit 1) | no progress: pos (1058 5903 376) seg 16/27 off 3 target (1060 5906) yaw 135 err -75 deg, to end 814; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 10:12 | 01_01 | does not pass (exit 1) | no progress: pos (713 6477 218) seg 2/27 off 52 target (644 6517) yaw 151 err -1 deg, to end 790; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 10:14 | 01_01 | does not pass (exit 1) | no progress: pos (978 6464 313) seg 10/27 off 23 target (955 6490) yaw 123 err 8 deg, to end 532; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:05 | 02_011 | does not pass (exit 1) | no progress: pos (-1189 2590 -1225) seg 22/23 off inf target (-1192 2616) yaw 86 err 9 deg, to end 176; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:15 | 02_011 | does not pass (exit 1) | no progress: pos (-1167 2531 -1215) seg 25/31 off 25 target (-1138 2472) yaw -108 err 44 deg, to end 228; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:22 | 02_02 | does not pass (exit 1) | no progress: pos (-1060 2879 -1372) seg 0/5 off 30 target (-1068 2945) yaw 88 err 8 deg, to end 805; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:24 | 02_021 | does not pass (exit 1) | no progress: pos (-972 3618 -1487) seg 0/3 off 31 target (-1037 3638) yaw 171 err -8 deg, to end 390; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:27 | 02_021 | does not pass (exit 1) | no progress: pos (-1141 4144 -1487) seg 3/5 off 2 target (-1140 4160) yaw 108 err -22 deg, to end 16; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:32 | 02_021 | crash | crash_20261102_113225.txt, `exception C0000005 at 00007FF6FA982B09 (exe+3B22B09) p0=0 p1=100006E6C`, `guest thread 00000006 '': lr 82E88D40 82733B34 82761B04` |
| 2026-11-02 11:35 | 02_021 | crash | crash_20261102_113507.txt, `exception C0000005 at 00007FF6FBF42B09 (exe+3B22B09) p0=0 p1=100006E6C`, `guest thread 00000006 '': lr 8276389C 823FC01C 82964A1C 82926B78 82926E94 8298627C 82761A60` |
| 2026-11-02 11:39 | 02_021 | does not pass (exit 1) | no progress: pos (-1675 3921 -1937) seg 28/29 off 6 target (-1613 3903) yaw -8 err -9 deg, to end 65; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:46 | 02_021 | does not pass (exit 1) | no progress: pos (-1888 4003 -1929) seg 27/30 off 60 target (-1775 3963) yaw 65 err -85 deg, to end 293; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:51 | 02_021 | does not pass (exit 1) | no progress: pos (-1708 3971 -1937) seg 28/30 off 38 target (-1700 3925) yaw -72 err -9 deg, to end 117; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 11:57 | 02_021 | does not pass (exit 1) | no progress: pos (-1861 4029 -1937) seg 27/31 off 23 target (-1808 3993) yaw -41 err 6 deg, to end 279; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:04 | 02_03 | does not pass (exit 1) | no progress: pos (-313 3355 -1700) seg 4/7 off 4 target (-319 3255) yaw 115 err 152 deg, to end 316; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:07 | 02_03 | does not pass (exit 1) | no progress: pos (-312 3356 -1700) seg 4/7 off 4 target (-319 3256) yaw 115 err 151 deg, to end 317; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:25 | 02_032 | does not pass (exit 1) | no progress: pos (400 3320 -1550) seg 1/4 off 15 target (362 3273) yaw -101 err -28 deg, to end 869; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:40 | 02_033 | does not pass (exit 1) | no progress: pos (39 3211 -1550) seg 0/8 off 16 target (137 3187) yaw -22 err 8 deg, to end 2041; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:48 | 02_033 | does not pass (exit 1) | no progress: pos (3021 3380 -2144) seg 24/30 off inf target (1543 3410) yaw 172 err 7 deg, to end 967; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 12:54 | 02_033 | does not pass (exit 1) | no progress: pos (3021 3374 -2144) seg 22/23 off inf target (1475 3137) yaw -179 err 8 deg, to end 1542; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:01 | 02_033 | does not pass (exit 1) | no progress: pos (1467 2729 -1700) seg 16/23 off 35 target (1475 2742) yaw 18 err 42 deg, to end 581; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:06 | 02_033 | does not pass (exit 1) | no progress: pos (1476 2732 -1700) seg 17/24 off 41 target (1478 2735) yaw -158 err -162 deg, to end 578; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:13 | 02_04 | does not pass (exit 1) | no progress: pos (3021 3377 -2144) seg 1/3 off inf target (2150 3376) yaw 175 err 5 deg, to end 256; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:22 | 02_04 | does not pass (exit 1) | no progress: pos (2645 3333 -4450) seg 1/3 off inf target (2140 3370) yaw -178 err -6 deg, to end 507; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:29 | 02_05 | does not pass (exit 1) | no progress: pos (3879 2711 -4826) seg 16/21 off 58 target (3905 2654) yaw -61 err -5 deg, to end 42; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:33 | 02_05 | does not pass (exit 1) | no progress: pos (3828 2669 -4828) seg 16/22 off 7 target (3845 2650) yaw -40 err -8 deg, to end 89; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:38 | 02_05 | does not pass (exit 1) | no progress: pos (3852 2647 -4829) seg 18/23 off 24 target (3934 2662) yaw -0 err 11 deg, to end 105; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:42 | 02_05 | does not pass (exit 1) | no progress: pos (3840 2650 -4829) seg 16/23 off 3 target (3845 2650) yaw -45 err 48 deg, to end 104; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:49 | 02_051 | does not pass (exit 1) | no progress: pos (4139 3676 -5018) seg 2/11 off 1 target (4182 3717) yaw 29 err 14 deg, to end 2473; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 13:54 | 02_051 | does not pass (exit 1) | no progress: pos (5020 4412 -5096) seg 11/20 off 35 target (5120 4448) yaw 16 err 3 deg, to end 1324; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:06 | 02_051 | does not pass (exit 1) | no progress: pos (6014 5212 -5070) seg 17/20 off 8 target (6008 5288) yaw 78 err 17 deg, to end 87; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:12 | 01_00 | does not pass (exit 1) | no progress: pos (2916 9642 -112) seg 45/107 off 5 target (2922 9702) yaw 71 err 13 deg, to end 2828; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:28 | 02_031 | does not pass (exit 1) | no progress: pos (515 3715 -1550) seg 18/20 off 8 target (455 3723) yaw -173 err -14 deg, to end 102; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:41 | 01_011 | does not pass (exit 1) |   cutscene: stands still, A for a choice |
| 2026-11-02 14:44 | 02_021 | does not pass (exit 1) | no progress: pos (-1100 4147 -1487) seg 2/34 off 10 target (-1152 4178) yaw 159 err -10 deg, to end 568; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:48 | 02_021 | does not pass (exit 1) | no progress: pos (-1141 4153 -1487) seg 4/34 off 4 target (-1124 4055) yaw 180 err 100 deg, to end 534; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 14:53 | 02_021 | does not pass (exit 1) | no progress: pos (-2038 4411 -1825) seg 23/34 off 4 target (-2093 4437) yaw 159 err -4 deg, to end 663; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 15:05 | 01_01 | does not pass (exit 1) | no progress: pos (1030 5918 413) seg 16/27 off 12 target (1060 5906) yaw -30 err 9 deg, to end 817; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 15:32 | 02_05 | does not pass (exit 1) | no progress: pos (3821 2666 -4828) seg 16/23 off 1 target (3845 2650) yaw -43 err 8 deg, to end 95; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 15:38 | 02_05 | does not pass (exit 1) | no progress: pos (3818 2660 -4828) seg 16/23 off 6 target (3845 2650) yaw -29 err 8 deg, to end 102; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 15:49 | 02_05 | does not pass (exit 1) | no progress: pos (3840 2650 -4829) seg 16/23 off 3 target (3845 2650) yaw -47 err 50 deg, to end 104; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 15:56 | 02_05 | does not pass (exit 1) | no progress: pos (3875 2644 -4829) seg 18/23 off 3 target (3845 2650) yaw 176 err -8 deg, to end 108; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 16:01 | 02_05 | does not pass (exit 1) | no progress: pos (3824 2669 -4828) seg 16/23 off 5 target (3845 2650) yaw -50 err 8 deg, to end 91; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 16:10 | --help | does not pass (exit 1) | no route C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\tools\routes\--help.path |
| 2026-11-02 16:22 | 01_011 | does not pass (exit 1) | no progress: pos (686 5812 122) seg 6/7 off 5 target (629 5905) yaw 125 err -4 deg, to end 67; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 16:43 | 02_033 | does not pass (exit 1) | no progress: pos (1422 2721 -1700) seg 17/24 off 87 target (1428 2711) yaw -173 err 112 deg, to end 592; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 16:54 | 01_011 | does not pass (exit 1) | no progress: pos (691 5786 118) seg 6/7 off 32 target (629 5905) yaw 126 err -8 deg, to end 70; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 17:15 | 01_021 | does not pass (exit 1) | no progress: pos (3949 5721 -237) seg 22/25 off 0 target (3973 5700) yaw -38 err -4 deg, to end 293; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
| 2026-11-02 17:31 | 02_031 | does not pass (exit 1) | no progress: pos (473 3732 -1550) seg 19/21 off 9 target (428 3683) yaw -352 err -141 deg, to end 93; picture: C:\Users\max\DEV_BOARD\aot240\ArmyOfTwoThe40thDayRecompilation\work\run\shots\autopilot_stuck.png |
