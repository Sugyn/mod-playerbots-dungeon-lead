# Dungeon routes (LFD 3.3.5a) — boss order per LFD entry

Legend: `spawn` = static spawn in `creature` table (entry + x/y/z resolved), `script` = template exists but is spawned by instance script/summon, `unknown` = no template match. A heroic run takes its route by its heroic LFD id alone; that route is the normal route below plus the `heroic only` steps and the heroic pack rows, which are listed at the end (`tools/check_route_sql.py` checks it). Sources per dungeon are in `routes.tsv` comments.

## Vanilla

### Ragefire Chasm (LFD 4, map 389)

1. **Oggleflint** — entry 11517 @ (-147.5, 38.7, -38.8)
2. **Taragaman the Hungerer** — entry 11520 @ (-244.7, 150.1, -18.7)
3. **Jergosh the Invoker** — entry 11518 @ (-376.8, 209.2, -21.8)
4. **Bazzalan** — entry 11519 @ (-384.9, 146, 7.8) — upper walkway
### Wailing Caverns (LFD 1, map 43)

1. **Lady Anacondra** — entry 3671 @ (-67.8, 122.6, -92.8) — Screaming Gully
2. **Deviate Ravager** *(optional)* — entry 3636 @ (-60.8, 138.2, -91.6) — the way to Lord Cobrahn: lone Deviate Ravager
3. **Druid of the Fang** *(optional)* — entry 3840 @ (-35.4, 166.3, -96.1) — the way to Lord Cobrahn: a Deviate Guardian, a Deviate Ravager and a Druid of the Fang
4. **Deviate Guardian** *(optional)* — entry 3637 @ (-35.2, 198.1, -96.6) — the way to Lord Cobrahn: a Deviate Guardian and a Deviate Ravager
5. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 1** *(optional)* — entry 1 @ (-20, 211.8, -100.3) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 126 yd of path and the straight line leaves the mesh)
6. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 2** *(optional)* — entry 1 @ (-20.4, 241.4, -104.4) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 126 yd of path and the straight line leaves the mesh)
7. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 3** *(optional)* — entry 1 @ (-26.3, 275.8, -105.3) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 126 yd of path and the straight line leaves the mesh)
8. **Deviate Crocolisk** *(optional)* — entry 5053 @ (-52.3, 309.5, -106.4) — the way to Lord Cobrahn: lone Deviate Crocolisk
9. **Kresh** *(optional)* — entry 3653 @ (-64.4, 319.1, -106.7) — river turtle
10. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 4** *(optional)* — entry 1 @ (-73, 369.2, -104.2) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 125 yd of path and the straight line leaves the mesh)
11. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 5** *(optional)* — entry 1 @ (-94.5, 410.7, -105.7) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 125 yd of path and the straight line leaves the mesh)
12. **Cobrahn approach (bridge)** *(optional)* `derived` — entry 1 @ (-104.533, 427.733, -99.2298) — path bridge: the direct Kresh->Cobrahn path ends here; Cobrahn is reachable from here (entry=1 waypoint template that never spawns)
13. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 6** *(optional)* — entry 1 @ (-91.1, 429, -104.7) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 143 yd of path and the straight line leaves the mesh)
14. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 7** *(optional)* — entry 1 @ (-62.5, 432.8, -105.6) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 143 yd of path and the straight line leaves the mesh)
15. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 8** *(optional)* — entry 1 @ (-20, 457.5, -98.1) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 143 yd of path and the straight line leaves the mesh)
16. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 9** *(optional)* — entry 1 @ (9.5, 468.2, -86.5) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 143 yd of path and the straight line leaves the mesh)
17. **Deviate Viper** *(optional)* — entry 5755 @ (7.2, 454.9, -78.3) — the way to Lord Cobrahn: lone Deviate Viper
18. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 10** *(optional)* — entry 1 @ (1, 445.4, -74.5) — path anchor: the way from Lady Anacondra to Lord Cobrahn (the straight line leaves the mesh)
19. **Druid of the Fang** *(optional)* — entry 3840 @ (5, 440.3, -74.3) — the way to Lord Cobrahn: lone Druid of the Fang
20. **Druid of the Fang** *(optional)* — entry 3840 @ (-2.8, 420, -66.5) — the way to Lord Cobrahn: lone Druid of the Fang
21. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 11** *(optional)* — entry 1 @ (-0.1, 405.6, -60.2) — path anchor: the way from Lady Anacondra to Lord Cobrahn (the straight line leaves the mesh)
22. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 12** *(optional)* — entry 1 @ (8, 408.3, -59.3) — path anchor: the way from Lady Anacondra to Lord Cobrahn (the straight line leaves the mesh)
23. **Deviate Adder** *(optional)* — entry 5048 @ (23.5, 398.1, -59.4) — the way to Lord Cobrahn: lone Deviate Adder
24. **Druid of the Fang** *(optional)* — entry 3840 @ (52.5, 406.5, -63.5) — the way to Lord Cobrahn: lone Druid of the Fang
25. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 13** *(optional)* — entry 1 @ (50.9, 413.2, -63.7) — path anchor: the way from Lady Anacondra to Lord Cobrahn (the straight line leaves the mesh)
26. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 14** *(optional)* — entry 1 @ (60.8, 418.2, -63.2) — path anchor: the way from Lady Anacondra to Lord Cobrahn (the straight line leaves the mesh)
27. **Deviate Adder** *(optional)* — entry 5048 @ (65.1, 436.9, -64.3) — the way to Lord Cobrahn: lone Deviate Adder
28. **Deviate Python** *(optional)* — entry 8886 @ (42.1, 475, -65.9) — the way to Lord Cobrahn: two Deviate Pythons and a Druid of the Fang
29. **Wailing Caverns path Lady Anacondra to Lord Cobrahn 15** *(optional)* — entry 1 @ (19.4, 494.6, -61.1) — path anchor: the way from Lady Anacondra to Lord Cobrahn (a leg of 70 yd of path and the straight line leaves the mesh)
30. **Deviate Viper** *(optional)* — entry 5755 @ (-18.6, 493.6, -54.9) — the way to Lord Cobrahn: lone Deviate Viper
31. **Deviate Adder** *(optional)* — entry 5048 @ (-24.2, 478.8, -55.2) — the way to Lord Cobrahn: lone Deviate Adder
32. **Deviate Viper** *(optional)* — entry 5755 @ (-43.4, 480.2, -55.2) — the way to Lord Cobrahn: three Deviate Pythons, a Deviate Viper and a Druid of the Fang
33. **Deviate Adder** *(optional)* — entry 5048 @ (-79.3, 471.6, -67) — the way to Lord Cobrahn: a Deviate Adder, a Deviate Viper and a Druid of the Fang
34. **Druid of the Fang** *(optional)* — entry 3840 @ (-110.1, 451.1, -72.4) — the way to Lord Cobrahn: two Deviate Pythons, two Druids of the Fang and a Deviate Viper
35. **Deviate Adder** *(optional)* — entry 5048 @ (-123.7, 412.6, -72.7) — the way to Lord Cobrahn: lone Deviate Adder
36. **Lord Cobrahn** — entry 3669 @ (-151.1, 414.4, -72.6) — Fanglord 1/4. Dead end: no direct path from here to Verdan/Serpentis/Pythas/Skum/Naralex - return via the step 3 bridge
37. **Wailing Caverns path Lord Cobrahn to Lord Pythas 1** *(optional)* — entry 1 @ (-124.4, 423.2, -72.3) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
38. **Wailing Caverns path Lord Cobrahn to Lord Pythas 2** *(optional)* — entry 1 @ (-102.8, 446.7, -73.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
39. **Wailing Caverns path Lord Cobrahn to Lord Pythas 3** *(optional)* — entry 1 @ (-74.9, 472.2, -64.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
40. **Wailing Caverns path Lord Cobrahn to Lord Pythas 4** *(optional)* — entry 1 @ (-40.1, 480.5, -54.5) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
41. **Wailing Caverns path Lord Cobrahn to Lord Pythas 5** *(optional)* — entry 1 @ (6.9, 496.3, -57.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
42. **Wailing Caverns path Lord Cobrahn to Lord Pythas 6** *(optional)* — entry 1 @ (19.4, 495.6, -60.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
43. **Wailing Caverns path Lord Cobrahn to Lord Pythas 7** *(optional)* — entry 1 @ (26.1, 491, -62.8) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
44. **Wailing Caverns path Lord Cobrahn to Lord Pythas 8** *(optional)* — entry 1 @ (49.4, 456.3, -65.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
45. **Wailing Caverns path Lord Cobrahn to Lord Pythas 9** *(optional)* — entry 1 @ (60.3, 427.5, -64.1) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
46. **Wailing Caverns path Lord Cobrahn to Lord Pythas 10** *(optional)* — entry 1 @ (48.7, 412, -63.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
47. **Wailing Caverns path Lord Cobrahn to Lord Pythas 11** *(optional)* — entry 1 @ (39.1, 404.8, -60.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
48. **Wailing Caverns path Lord Cobrahn to Lord Pythas 12** *(optional)* — entry 1 @ (-0.7, 407.5, -61.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
49. **Wailing Caverns path Lord Cobrahn to Lord Pythas 13** *(optional)* — entry 1 @ (6.5, 461.3, -79.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
50. **Wailing Caverns path Lord Cobrahn to Lord Pythas 14** *(optional)* — entry 1 @ (3.8, 469.3, -88.5) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
51. **Wailing Caverns path Lord Cobrahn to Lord Pythas 15** *(optional)* — entry 1 @ (-41, 447.6, -104.1) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
52. **Wailing Caverns path Lord Cobrahn to Lord Pythas 16** *(optional)* — entry 1 @ (-61.4, 433.2, -105.5) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
53. **Wailing Caverns path Lord Cobrahn to Lord Pythas 17** *(optional)* — entry 1 @ (-91, 429.1, -104.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 546 yd of path and the straight line leaves the mesh)
54. **Cobrahn return (bridge)** *(optional)* `derived` — entry 1 @ (-104.533, 427.733, -99.2298) — same point as step 3 (return leg) - no direct path Cobrahn->Verdan
55. **Wailing Caverns path Lord Cobrahn to Lord Pythas 18** *(optional)* — entry 1 @ (-94.7, 411, -105.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
56. **Wailing Caverns path Lord Cobrahn to Lord Pythas 19** *(optional)* — entry 1 @ (-71.2, 369.5, -104.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
57. **Wailing Caverns path Lord Cobrahn to Lord Pythas 20** *(optional)* — entry 1 @ (-77.3, 330.3, -105.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
58. **Wailing Caverns path Lord Cobrahn to Lord Pythas 21** *(optional)* — entry 1 @ (-40.6, 299.9, -105.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
59. **Wailing Caverns path Lord Cobrahn to Lord Pythas 22** *(optional)* — entry 1 @ (-26.5, 276.2, -105.3) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
60. **Wailing Caverns path Lord Cobrahn to Lord Pythas 23** *(optional)* — entry 1 @ (-20.3, 240.8, -104.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
61. **Wailing Caverns path Lord Cobrahn to Lord Pythas 24** *(optional)* — entry 1 @ (-19.9, 212.2, -100.5) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
62. **Wailing Caverns path Lord Cobrahn to Lord Pythas 25** *(optional)* — entry 1 @ (-34, 192.6, -96) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
63. **Wailing Caverns path Lord Cobrahn to Lord Pythas 26** *(optional)* — entry 1 @ (-38.2, 169.1, -96.2) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
64. **Wailing Caverns path Lord Cobrahn to Lord Pythas 27** *(optional)* — entry 1 @ (-52.2, 127.1, -89.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 381 yd of path and the straight line leaves the mesh)
65. **Deviate Ravager** *(optional)* — entry 3636 @ (-53.6, 119.1, -89.5) — the way to Lord Pythas: lone Deviate Ravager
66. **path Lord Cobrahn to Lord Pythas 1** *(optional)* — entry 1 @ (-39.7, 158.9, -95) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 177 yd of path and the straight line leaves the mesh)
67. **path Lord Cobrahn to Lord Pythas 2** *(optional)* — entry 1 @ (-34.2, 192.2, -96) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 177 yd of path and the straight line leaves the mesh)
68. **path Lord Cobrahn to Lord Pythas 3** *(optional)* — entry 1 @ (-26.9, 199.7, -97.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 177 yd of path and the straight line leaves the mesh)
69. **path Lord Cobrahn to Lord Pythas 4** *(optional)* — entry 1 @ (-22.8, 191.8, -101.1) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 177 yd of path and the straight line leaves the mesh)
70. **path Lord Cobrahn to Lord Pythas 5** *(optional)* — entry 1 @ (-21, 167, -104.5) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 177 yd of path and the straight line leaves the mesh)
71. **Deviate Crocolisk** *(optional)* — entry 5053 @ (-39.1, 113.4, -106.2) — the way to Lord Pythas: lone Deviate Crocolisk
72. **Deviate Crocolisk** *(optional)* — entry 5053 @ (-79.1, 71.5, -106.2) — the way to Lord Pythas: lone Deviate Crocolisk
73. **path Lord Cobrahn to Lord Pythas 6** *(optional)* — entry 1 @ (-101.3, 67.7, -105.2) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 88 yd of path and the straight line leaves the mesh)
74. **path Lord Cobrahn to Lord Pythas 7** *(optional)* — entry 1 @ (-139.2, 68.3, -105.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 88 yd of path and the straight line leaves the mesh)
75. **Deviate Crocolisk** *(optional)* — entry 5053 @ (-161.5, 51.8, -106) — the way to Lord Pythas: lone Deviate Crocolisk
76. **path Lord Cobrahn to Lord Pythas 8** *(optional)* — entry 1 @ (-180.4, 47, -105) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
77. **path Lord Cobrahn to Lord Pythas 9** *(optional)* — entry 1 @ (-216.6, 20.2, -104.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
78. **path Lord Cobrahn to Lord Pythas 10** *(optional)* — entry 1 @ (-235.2, 10.2, -105.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
79. **path Lord Cobrahn to Lord Pythas 11** *(optional)* — entry 1 @ (-277.7, 11.1, -105.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
80. **path Lord Cobrahn to Lord Pythas 12** *(optional)* — entry 1 @ (-294.3, 12.7, -105.3) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
81. **path Lord Cobrahn to Lord Pythas 13** *(optional)* — entry 1 @ (-328.2, 34.9, -98.9) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
82. **path Lord Cobrahn to Lord Pythas 14** *(optional)* — entry 1 @ (-316.5, 48.4, -94.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
83. **path Lord Cobrahn to Lord Pythas 15** *(optional)* — entry 1 @ (-277, 38, -88.2) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 256 yd of path and the straight line leaves the mesh)
84. **Druid of the Fang** *(optional)* — entry 3840 @ (-265.9, 43.1, -87.7) — the way to Lord Pythas: a Deviate Shambler and a Druid of the Fang
85. **Druid of the Fang** *(optional)* — entry 3840 @ (-231.2, 50.8, -82.7) — the way to Lord Pythas: a Deviate Shambler and a Druid of the Fang
86. **path Lord Cobrahn to Lord Pythas 16** *(optional)* — entry 1 @ (-206, 66.9, -82) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 85 yd of path and the straight line leaves the mesh)
87. **path Lord Cobrahn to Lord Pythas 17** *(optional)* — entry 1 @ (-182.3, 83.5, -79.1) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 85 yd of path and the straight line leaves the mesh)
88. **path Lord Cobrahn to Lord Pythas 18** *(optional)* — entry 1 @ (-166.4, 80.1, -75.7) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 85 yd of path and the straight line leaves the mesh)
89. **Deviate Lasher** *(optional)* — entry 5055 @ (-160.3, 70.9, -75.8) — the way to Lord Pythas: four Deviate Lashers
90. **path Lord Cobrahn to Lord Pythas 19** *(optional)* — entry 1 @ (-144.5, 39, -75.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 81 yd of path and the straight line leaves the mesh)
91. **Deviate Lasher** *(optional)* — entry 5055 @ (-150, -6.1, -75.9) — the way to Lord Pythas: three Deviate Lashers
92. **path Lord Cobrahn to Lord Pythas 20** *(optional)* — entry 1 @ (-156, -21.7, -78.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (the straight line leaves the mesh)
93. **Deviate Lasher** *(optional)* — entry 5055 @ (-162.5, -50.1, -77.1) — the way to Lord Pythas: four Deviate Lashers
94. **path Lord Cobrahn to Lord Pythas 21** *(optional)* — entry 1 @ (-164.6, -65, -71.6) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 84 yd of path and the straight line leaves the mesh)
95. **path Lord Cobrahn to Lord Pythas 22** *(optional)* — entry 1 @ (-161.2, -88.4, -66.3) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 84 yd of path and the straight line leaves the mesh)
96. **path Lord Cobrahn to Lord Pythas 23** *(optional)* — entry 1 @ (-155, -94.7, -66.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 84 yd of path and the straight line leaves the mesh)
97. **Deviate Shambler** *(optional)* — entry 5761 @ (-120.5, -101, -72.8) — the way to Lord Pythas: lone Deviate Shambler
98. **path Lord Cobrahn to Lord Pythas 24** *(optional)* — entry 1 @ (-103.7, -118.8, -78.4) — path anchor: the way from Lord Cobrahn to Lord Pythas (a leg of 69 yd of path and the straight line leaves the mesh)
99. **Deviate Shambler** *(optional)* — entry 5761 @ (-69.5, -144.7, -79.3) — the way to Lord Pythas: two Deviate Shamblers and an Evolving Ectoplasm
100. **Deviate Shambler** *(optional)* — entry 5761 @ (-49.5, -184.7, -74.7) — the way to Lord Pythas: lone Deviate Shambler
101. **Druid of the Fang** *(optional)* — entry 3840 @ (-36, -188.9, -74.2) — the way to Lord Pythas: lone Druid of the Fang
102. **Deviate Lasher** *(optional)* — entry 5055 @ (4.9, -207.1, -81) — the way to Lord Pythas: lone Deviate Lasher
103. **Deviate Shambler** *(optional)* — entry 5761 @ (22.7, -238.8, -78.3) — the way to Lord Pythas: lone Deviate Shambler
104. **Lord Pythas** — entry 3670 @ (36.8, -241.1, -79.5) — Fanglord 3/4
105. **Wailing Caverns path Lord Pythas to Skum 1** *(optional)* — entry 1 @ (6.4, -245.4, -72.1) — path anchor: the way from Lord Pythas to Skum (the straight line leaves the mesh)
106. **Deviate Lasher** *(optional)* — entry 5055 @ (-4.8, -255.5, -69.2) — the way to Skum: lone Deviate Lasher
107. **Druid of the Fang** *(optional)* — entry 3840 @ (-29.1, -264.2, -67.8) — the way to Lord Serpentis: lone Druid of the Fang
108. **Druid of the Fang** *(optional)* — entry 3840 @ (-55.1, -249.6, -68.7) — the way to Skum: lone Druid of the Fang
109. **Wailing Caverns path Lord Pythas to Skum 2** *(optional)* — entry 1 @ (-57.7, -255.8, -68) — path anchor: the way from Lord Pythas to Skum (the straight line leaves the mesh)
110. **Wailing Caverns path Lord Pythas to Skum 3** *(optional)* — entry 1 @ (-75, -259, -64.2) — path anchor: the way from Lord Pythas to Skum (the straight line leaves the mesh)
111. **Wailing Caverns path Lord Pythas to Skum 4** *(optional)* — entry 1 @ (-88.1, -261.1, -53.6) — path anchor: the way from Lord Pythas to Skum (the straight line leaves the mesh)
112. **Druid of the Fang** *(optional)* — entry 3840 @ (-96.5, -262.3, -55.4) — the way to Skum: lone Druid of the Fang
113. **Evolving Ectoplasm** *(optional)* — entry 3640 @ (-109.2, -260.4, -57.2) — the way to Skum: lone Evolving Ectoplasm
114. **Deviate Venomwing** *(optional)* — entry 5756 @ (-123.4, -246.8, -62) — the way to Skum: a Deviate Venomwing and a Druid of the Fang
115. **Wailing Caverns path Lord Pythas to Skum 5** *(optional)* — entry 1 @ (-149.6, -230.4, -70.1) — path anchor: the way from Lord Pythas to Skum (a leg of 77 yd of path and the straight line leaves the mesh)
116. **Deviate Venomwing** *(optional)* — entry 5756 @ (-193, -237.8, -70.1) — the way to Skum: lone Deviate Venomwing
117. **Deviate Dreadfang** *(optional)* — entry 5056 @ (-221, -248.7, -64.5) — the way to Skum: a Deviate Dreadfang and a Druid of the Fang
118. **Wailing Caverns path Lord Pythas to Skum 6** *(optional)* — entry 1 @ (-242.5, -282.4, -65.1) — path anchor: the way from Lord Pythas to Skum (a leg of 72 yd of path and the straight line leaves the mesh)
119. **Druid of the Fang** *(optional)* — entry 3840 @ (-269.4, -297.8, -67.7) — the way to Skum: two Druids of the Fang
120. **Wailing Caverns path Lord Pythas to Skum 7** *(optional)* — entry 1 @ (-267.1, -299.5, -67.9) — path anchor: the way from Lord Pythas to Skum (the straight line leaves the mesh)
121. **Skum** *(optional)* — entry 3674 @ (-285.6, -313, -69.2) — reachable directly from Pythas; the way on leads back past the Druids of the Fang to the ledge
122. **Wailing Caverns path Lord Pythas to Lord Serpentis 1** *(optional)* — entry 1 @ (-266, -298.9, -67.9) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 110 yd of path and the straight line leaves the mesh)
123. **Wailing Caverns path Lord Pythas to Lord Serpentis 2** *(optional)* — entry 1 @ (-268.1, -277.8, -62.5) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 110 yd of path and the straight line leaves the mesh)
124. **Wailing Caverns path Lord Pythas to Lord Serpentis 3** *(optional)* — entry 1 @ (-276.6, -238.7, -61.7) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 110 yd of path and the straight line leaves the mesh)
125. **Druid of the Fang** *(optional)* — entry 3840 @ (-275.8, -213.7, -63.7) — the way to Lord Serpentis: a Deviate Dreadfang, a Deviate Venomwing and a Druid of the Fang
126. **Wailing Caverns path Lord Pythas to Lord Serpentis 4** *(optional)* — entry 1 @ (-270.7, -200.2, -61) — path anchor: the way from Lord Pythas to Lord Serpentis (the straight line leaves the mesh)
127. **Wailing Caverns path Lord Pythas to Lord Serpentis 5** *(optional)* — entry 1 @ (-275.8, -192, -61.8) — path anchor: the way from Lord Pythas to Lord Serpentis (the straight line leaves the mesh)
128. **Wailing Caverns path Lord Pythas to Lord Serpentis 6** *(optional)* — entry 1 @ (-275.6, -183.2, -60.4) — path anchor: the way from Lord Pythas to Lord Serpentis (the straight line leaves the mesh)
129. **Deviate Dreadfang** *(optional)* — entry 5056 @ (-271.5, -179.9, -60.2) — the way to Lord Serpentis: lone Deviate Dreadfang
130. **Deviate Dreadfang** *(optional)* — entry 5056 @ (-307.4, -147.5, -61.3) — the way to Lord Serpentis: lone Deviate Dreadfang
131. **Deviate Dreadfang** *(optional)* — entry 5056 @ (-304.7, -104.3, -63.8) — the way to Lord Serpentis: lone Deviate Dreadfang
132. **Wailing Caverns path Lord Pythas to Lord Serpentis 7** *(optional)* — entry 1 @ (-316.2, -66.8, -63.8) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 111 yd of path and the straight line leaves the mesh)
133. **Wailing Caverns path Lord Pythas to Lord Serpentis 8** *(optional)* — entry 1 @ (-304.3, -32.4, -60.8) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 111 yd of path and the straight line leaves the mesh)
134. **Upper level ledge (bridge)** *(optional)* — entry 1 @ (-293.9, 1.3, -58.1) — path bridge: the main level ends at this ledge; the upper level of Serpentis and Verdan begins 6 yd below and 5 yd in front of it: the party drops down
135. **Upper level landing (bridge)** *(optional)* — entry 1 @ (-282.7, 12.6, -62.3) — path bridge: first point of the upper level after the drop from the ledge; the navmesh does not link the two
136. **Wailing Caverns path Lord Pythas to Lord Serpentis 9** *(optional)* — entry 1 @ (-269.5, 35.3, -56.7) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 85 yd of path and the straight line leaves the mesh)
137. **Wailing Caverns path Lord Pythas to Lord Serpentis 10** *(optional)* — entry 1 @ (-254.4, 52.5, -53.2) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 85 yd of path and the straight line leaves the mesh)
138. **Deviate Venomwing** *(optional)* — entry 5756 @ (-219.9, 58.7, -48.9) — the way to Lord Serpentis: lone Deviate Venomwing
139. **Deviate Venomwing** *(optional)* — entry 5756 @ (-193.7, 43.2, -47.9) — the way to Lord Serpentis: lone Deviate Venomwing
140. **Druid of the Fang** *(optional)* — entry 3840 @ (-191.8, 61.3, -47.7) — the way to Lord Serpentis: two Deviate Lashers and a Druid of the Fang
141. **Wailing Caverns path Lord Pythas to Lord Serpentis 11** *(optional)* — entry 1 @ (-172, 54.5, -40.9) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 83 yd of path and the straight line leaves the mesh)
142. **Wailing Caverns path Lord Pythas to Lord Serpentis 12** *(optional)* — entry 1 @ (-157.7, 42.5, -35.3) — path anchor: the way from Lord Pythas to Lord Serpentis (a leg of 83 yd of path and the straight line leaves the mesh)
143. **Deviate Dreadfang** *(optional)* — entry 5056 @ (-145.7, 2.4, -28.6) — the way to Lord Serpentis: lone Deviate Dreadfang
144. **Deviate Venomwing** *(optional)* — entry 5756 @ (-111, -16.1, -28.5) — the way to Lord Serpentis: lone Deviate Venomwing
145. **Lord Serpentis** — entry 3673 @ (-120.2, -24.6, -28.6) — Fanglord 4/4; reached over the upper level from the ledge. With all four Fanglords dead the Naralex escort can start
146. **Wailing Caverns path Lord Serpentis to Verdan the Everliving 1** *(optional)* — entry 1 @ (-100.9, 4.2, -29.7) — path anchor: the way from Lord Serpentis to Verdan the Everliving (a leg of 69 yd of path)
147. **Verdan the Everliving** *(optional)* — entry 5775 @ (-81.9, 32.3, -31) — on the upper level behind Serpentis; the navmesh does not link his platform to the caves below it
148. **Disciple of Naralex** **[UNSUPPORTED]** — Naralex escort: the Disciple of Naralex starts it once the four Fanglords are dead and it spawns Mutanus; unsupported: no step talks to him or follows the escort
149. **Mutanus the Devourer** **[event]** `script` — entry 3654 (no static spawn) — script-spawned by escort
### Deadmines (LFD 6, map 36)

1. **Rhahk'Zor** — entry 644 @ (-192.9, -448.2, 54.4)
2. **Deadmines path Rhahk'Zor to Sneed's Shredder 1** *(optional)* — entry 1 @ (-188.9, -475.9, 54.2) — path anchor: the way from Rhahk'Zor to Sneed's Shredder (the straight line leaves the mesh)
3. **Defias Miner** *(optional)* — entry 598 @ (-197.4, -490.7, 54) — the way to Sneed's Shredder: lone Defias Miner
4. **Defias Miner** *(optional)* — entry 598 @ (-186.5, -506.3, 53.4) — the way to Sneed's Shredder: lone Defias Miner
5. **Defias Miner** *(optional)* — entry 598 @ (-198.7, -510.1, 53.5) — the way to Sneed's Shredder: two Defias Miners
6. **Defias Miner** *(optional)* — entry 598 @ (-207.6, -499.2, 51) — the way to Sneed's Shredder: lone Defias Miner
7. **Defias Miner** *(optional)* — entry 598 @ (-222, -500.2, 49.6) — the way to Sneed's Shredder: lone Defias Miner
8. **Defias Miner** *(optional)* — entry 598 @ (-219.4, -485.8, 49.5) — the way to Sneed's Shredder: lone Defias Miner
9. **Defias Miner** *(optional)* — entry 598 @ (-233.5, -490.3, 49.6) — the way to Sneed's Shredder: lone Defias Miner
10. **Heavy Door to Sneed's Shredder** **[door]** `gameobject` — entry 17153 @ (-262.714, -482.361, 49.4353) — no script opens it; the leader opens it by hand before the walk goes through
11. **Goblin Woodcarver** *(optional)* — entry 641 @ (-277.3, -494.1, 49.6) — the way to Sneed's Shredder: two Goblin Woodcarvers
12. **Sneed's Shredder** — entry 642 @ (-289.5, -513, 49.7) — Sneed pops out after shredder dies (script); encounter=643
13. **Deadmines path Sneed's Shredder to Gilnid 1** *(optional)* — entry 1 @ (-290.3, -542.9, 49.5) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
14. **Goblin Woodcarver** *(optional)* — entry 641 @ (-283.2, -560, 49.5) — the way to Gilnid: lone Goblin Woodcarver
15. **Defias Strip Miner** *(optional)* — entry 4416 @ (-297.8, -567.2, 50.1) — the way to Gilnid: lone Defias Strip Miner
16. **Defias Strip Miner** *(optional)* — entry 4416 @ (-294.3, -584.5, 49.8) — the way to Gilnid: two Defias Strip Miners
17. **Defias Strip Miner** *(optional)* — entry 4416 @ (-305.7, -579.8, 48.8) — the way to Gilnid: lone Defias Strip Miner
18. **Deadmines path Sneed's Shredder to Gilnid 2** *(optional)* — entry 1 @ (-295.2, -596.1, 48.5) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
19. **Defias Strip Miner** *(optional)* — entry 4416 @ (-281.7, -601.4, 50.8) — the way to Gilnid: lone Defias Strip Miner
20. **Defias Strip Miner** *(optional)* — entry 4416 @ (-280.8, -588.1, 51) — the way to Gilnid: two Defias Strip Miners
21. **Defias Strip Miner** *(optional)* — entry 4416 @ (-275.5, -574.5, 50.5) — the way to Gilnid: lone Defias Strip Miner
22. **Goblin Woodcarver** *(optional)* — entry 641 @ (-263.5, -571.3, 51) — the way to Gilnid: lone Goblin Woodcarver
23. **Defias Strip Miner** *(optional)* — entry 4416 @ (-259.3, -587.7, 51) — the way to Gilnid: lone Defias Strip Miner
24. **Heavy Door to the goblin foundry** **[door]** `gameobject` — entry 17154 @ (-242.965, -578.561, 51.1366) — no script opens it; the leader opens it by hand before the walk goes through
25. **Deadmines path Sneed's Shredder to Gilnid 3** *(optional)* — entry 1 @ (-209.6, -556.8, 51.6) — path anchor: the way from Sneed's Shredder to Gilnid (a leg of 66 yd of path and the straight line leaves the mesh)
26. **Goblin Craftsman** *(optional)* — entry 1731 @ (-183.2, -564.6, 51.2) — goblin foundry: the ramp's goblins are pulled one by one before Gilnid, or they join him
27. **Goblin Craftsman** *(optional)* — entry 1731 @ (-188.7, -600.5, 36.6) — goblin foundry: ramp 2
28. **Goblin Craftsman** *(optional)* — entry 1731 @ (-203.3, -602.7, 30.4) — goblin foundry: ramp 3
29. **Goblin Engineer** *(optional)* — entry 622 @ (-209.0, -590.7, 21.0) — goblin foundry: bottom of the ramp; pulled up to the ramp, out of reach of the goblins on the floor; stand=-197/-598/34.3
30. **Deadmines path Sneed's Shredder to Gilnid 4** *(optional)* — entry 1 @ (-221.6, -594.4, 21.7) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
31. **Deadmines path Sneed's Shredder to Gilnid 5** *(optional)* — entry 1 @ (-214.1, -576, 21.2) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
32. **Goblin Craftsman** *(optional)* — entry 1731 @ (-209.6, -568.1, 21.0) — goblin foundry: floor west
33. **Deadmines path foundry floor** *(optional)* — entry 1 @ (-197.3, -571.2, 21.3) — path anchor on the foundry floor between the west and the centre groups; the straight way between them crosses the Box of Assorted Parts and passes the smelting pots (their models stop a player)
34. **Goblin Engineer** *(optional)* — entry 622 @ (-196.8, -582.3, 21.0) — goblin foundry: floor centre
35. **Goblin Engineer** *(optional)* — entry 622 @ (-208.0, -546.8, 19.3) — goblin foundry: floor north
36. **Goblin Craftsman** *(optional)* — entry 1731 @ (-186.9, -553.6, 19.3) — goblin foundry: by Gilnid north
37. **Deadmines path Sneed's Shredder to Gilnid 6** *(optional)* — entry 1 @ (-202, -597.4, 21.2) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
38. **Goblin Craftsman** *(optional)* — entry 1731 @ (-198.9, -603.8, 19.3) — goblin foundry: by Gilnid south
39. **Deadmines path Sneed's Shredder to Gilnid 7** *(optional)* — entry 1 @ (-201.9, -597.2, 21.2) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
40. **Deadmines path Sneed's Shredder to Gilnid 8** *(optional)* — entry 1 @ (-197.7, -585.1, 21.2) — path anchor: the way from Sneed's Shredder to Gilnid (the straight line leaves the mesh)
41. **Gilnid** — entry 1763 @ (-177.4, -574.5, 19.3)
42. **Defias Taskmaster** *(optional)* — entry 4417 @ (-149.2, -580.6, 19.3) — the way to Mr. Smite: a Defias Strip Miner and a Defias Taskmaster
43. **Defias Strip Miner** *(optional)* — entry 4416 @ (-131.7, -578.8, 18.7) — the way to Mr. Smite: lone Defias Strip Miner
44. **Defias Strip Miner** *(optional)* — entry 4416 @ (-135.1, -593.7, 17.9) — the way to Mr. Smite: lone Defias Strip Miner
45. **Defias Strip Miner** *(optional)* — entry 4416 @ (-127.4, -607.5, 15.2) — the way to Mr. Smite: three Defias Strip Miners and a Defias Overseer
46. **Defias Strip Miner** *(optional)* — entry 4416 @ (-115.2, -621.2, 14.1) — the way to Mr. Smite: three Defias Strip Miners
47. **Defias Gunpowder** `gameobject` — entry 17155 @ (-110.4, -620.3, 14.3) — powder keg - opening it brings Defias Taskmasters
48. **Deadmines path Gilnid to Mr. Smite 1** *(optional)* — entry 1 @ (-118.6, -620.2, 15.1) — path anchor: the way from Gilnid to Mr. Smite (the straight line leaves the mesh)
49. **Deadmines path Gilnid to Mr. Smite 2** *(optional)* — entry 1 @ (-123.3, -629.1, 14.3) — path anchor: the way from Gilnid to Mr. Smite (the straight line leaves the mesh)
50. **Deadmines path Gilnid to Mr. Smite 3** *(optional)* — entry 1 @ (-121.2, -633.8, 13.5) — path anchor: the way from Gilnid to Mr. Smite (the straight line leaves the mesh)
51. **Defias Strip Miner** *(optional)* — entry 4416 @ (-104.4, -640.8, 8.8) — the way to Mr. Smite: lone Defias Strip Miner
52. **Defias Strip Miner** *(optional)* — entry 4416 @ (-115.4, -651.5, 8.2) — the way to Mr. Smite: lone Defias Strip Miner
53. **Defias Cannon** `gameobject` — entry 16398 @ (-105.1, -655.7, 7.8) — loaded with the gunpowder - blows the Iron Clad Door
54. **Deadmines path Defias Cannon to the Iron Clad Door** *(optional)* — entry 1 @ (-103.0, -655.0, 7.8) — path anchor on the open floor east of the Defias Cannon; the straight way from the cannon to the Iron Clad Door leads through its model (a player is stopped)
55. **Iron door to Ironclad Cove** **[door]** `gameobject` — entry 16397 @ (-100.502, -668.771, 7.41049) — Defias Gunpowder on cannon / rogue lockpick
56. **Deadmines path cove tunnel mouth** *(optional)* — entry 1 @ (-100, -676, 7.7) — path anchor: mouth of the tunnel on the pier; the first pack is pulled from here; 25 yd or more from the Goblin Shipbuilders at the crane (they are left alone)
57. **Defias Squallshaper** *(optional)* — entry 1732 @ (-96, -714, 9) — pier: a Squallshaper and a Pirate; pulled from the tunnel mouth (the crane Shipbuilders west of the pier are not part of it)
58. **Defias Pirate** *(optional)* — entry 657 @ (-80, -729, 9) — pier: lone Pirate
59. **Defias Squallshaper** *(optional)* — entry 1732 @ (-60, -731, 9) — pier: lone Squallshaper
60. **Defias Squallshaper** *(optional)* — entry 1732 @ (-47, -729, 9) — pier: two Squallshapers
61. **Defias Pirate** *(optional)* — entry 657 @ (-31, -728, 8) — pier: lone Pirate
62. **Defias Squallshaper** *(optional)* — entry 1732 @ (-23, -736, 9) — pier: lone Squallshaper
63. **Defias Pirate** *(optional)* — entry 657 @ (-15, -725, 8) — pier: lone Pirate
64. **Defias Pirate** *(optional)* — entry 657 @ (-9, -741, 9) — pier: lone Pirate
65. **Defias Blackguard** *(optional)* — entry 636 @ (0, -782, 10) — foot of the gangplank: two Blackguards
66. **Mr. Smite** — entry 646 @ (-22.8, -797.3, 20.4) — stealthed elites first; the bridge of the ship where the gangplank ends: the way to Cookie leaves left (south) from here; the way on to the upper deck right (north-west)
67. **Defias Squallshaper** *(optional)* — entry 1732 @ (-22, -812, 20) — way to Cookie: lone Squallshaper
68. **Defias Pirate** *(optional)* — entry 657 @ (-21, -836, 20) — way to Cookie: three Pirates
69. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-43, -852, 19) — way to Cookie: lone Shipbuilder on the deck
70. **Cookie** *(optional)* — entry 645 @ (-67.6, -853.7, 17.1) — stern deck south of the bridge; killed right after Mr. Smite; before the ship is climbed
71. **Defias Pirate** *(optional)* — entry 657 @ (-86, -857, 17) — beyond Cookie: two Pirates
72. **Defias Squallshaper** *(optional)* — entry 1732 @ (-103, -848, 17) — beyond Cookie: lone Squallshaper
73. **Defias Squallshaper** *(optional)* — entry 1732 @ (-118, -838, 17) — stern: two Squallshapers
74. **Deadmines path Cookie way back 1** *(optional)* — entry 1 @ (-34, -844, 19.1) — path anchor: the way back from Cookie to the bridge
75. **Deadmines path Cookie way back 2** *(optional)* — entry 1 @ (-21, -809, 19.7) — path anchor: back at the bridge
76. **Defias Pirate** *(optional)* — entry 657 @ (-37, -794, 19) — north side of the deck: two Pirates and a Shipbuilder
77. **Defias Squallshaper** *(optional)* — entry 1732 @ (-57, -782, 18) — north side of the deck: patrolling Squallshaper
78. **Defias Pirate** *(optional)* — entry 657 @ (-80, -782, 17) — north side of the deck: lone Pirate
79. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-94, -787, 17) — north side of the deck: a Shipbuilder and a Pirate
80. **Defias Squallshaper** *(optional)* — entry 1732 @ (-111, -795, 17) — stern: lone Squallshaper
81. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-124, -789, 17) — stern: a Shipbuilder and a Pirate
82. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-123, -806, 17) — stern: lone Shipbuilder
83. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-123, -824, 17) — stern: lone Shipbuilder
84. **Deadmines path deck stairs** *(optional)* — entry 1 @ (-104, -784, 21.1) — path anchor: foot of the stairs to the upper decks
85. **Defias Squallshaper** *(optional)* — entry 1732 @ (-84, -776, 27) — middle deck: a Squallshaper and a Pirate
86. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-83, -791, 26) — middle deck: lone Shipbuilder
87. **Defias Squallshaper** *(optional)* — entry 1732 @ (-106, -793, 28) — middle deck: lone Squallshaper
88. **Goblin Shipbuilder** *(optional)* — entry 3947 @ (-98, -806, 31) — stairs: lone Shipbuilder
89. **Deadmines path upper deck stairs** *(optional)* — entry 1 @ (-93, -800, 34) — path anchor: top of the stairs to the upper deck
90. **Defias Squallshaper** *(optional)* — entry 1732 @ (-78, -797, 38) — upper deck: a Squallshaper and a Shipbuilder
91. **Defias Pirate** *(optional)* — entry 657 @ (-66, -794, 39) — upper deck: lone Pirate
92. **Defias Pirate** *(optional)* — entry 657 @ (-53, -791, 39) — upper deck: lone Pirate
93. **Defias Squallshaper** *(optional)* — entry 1732 @ (-40, -798, 39) — upper deck: lone Squallshaper
94. **Defias Pirate** *(optional)* — entry 657 @ (-68, -809, 41) — upper deck: a Pirate and a Squallshaper before the captain
95. **Captain Greenskin** — entry 647 @ (-59.6, -820.1, 41.6) — on ship
96. **Edwin VanCleef** — entry 639 @ (-87.4, -819.9, 39.3) — cabin; adds
### Shadowfang Keep (LFD 8, map 33)

1. **Shadowfang Whitescalp** *(optional)* — entry 3851 @ (-243.0, 2129.0, 87.1) — upper landing over the stairs to Rethilgore: cleared before his pull
2. **Bleak Worg** *(optional)* — entry 3861 @ (-236.6, 2118.5, 87.1) — upper landing over the stairs to Rethilgore: cleared before his pull
3. **Rethilgore** — entry 3914 @ (-252.1, 2123.1, 81.2) — pulled up to the landing over the stairs: on the stairs he cannot reach the tank and takes no damage; stand=-237/2140/87
4. **Shadowfang Keep path Rethilgore to Deathstalker Adamant 1** *(optional)* — entry 1 @ (-253.6, 2117.4, 81.3) — path anchor: the way from Rethilgore to Deathstalker Adamant (the straight line leaves the mesh)
5. **Deathstalker Adamant** — entry 3849 @ (-243.712, 2113.72, 81.2629) — Horde prisoner: 'Please unlock the courtyard door' after Rethilgore
6. **path Deathstalker Adamant to Sorcerer Ashcrombe 1** *(optional)* — entry 1 @ (-253.7, 2117.6, 81.3) — path anchor: the way from Deathstalker Adamant to Sorcerer Ashcrombe (the straight line leaves the mesh)
7. **path Deathstalker Adamant to Sorcerer Ashcrombe 2** *(optional)* — entry 1 @ (-253.9, 2121.3, 81.3) — path anchor: the way from Deathstalker Adamant to Sorcerer Ashcrombe (the straight line leaves the mesh)
8. **path Deathstalker Adamant to Sorcerer Ashcrombe 3** *(optional)* — entry 1 @ (-251, 2126.6, 81.3) — path anchor: the way from Deathstalker Adamant to Sorcerer Ashcrombe (the straight line leaves the mesh)
9. **Sorcerer Ashcrombe** — entry 3850 @ (-240.904, 2122.55, 81.2629) — Alliance prisoner: 'Please unlock the courtyard door' after Rethilgore
10. **path Sorcerer Ashcrombe to Razorclaw the Butcher 1** *(optional)* — entry 1 @ (-253, 2128.1, 81.3) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
11. **path Sorcerer Ashcrombe to Razorclaw the Butcher 2** *(optional)* — entry 1 @ (-249.4, 2143.1, 87.4) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
12. **path Sorcerer Ashcrombe to Razorclaw the Butcher 3** *(optional)* — entry 1 @ (-237.8, 2141.3, 87.3) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
13. **path Sorcerer Ashcrombe to Razorclaw the Butcher 4** *(optional)* — entry 1 @ (-236.8, 2142.4, 87.7) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
14. **Courtyard door** **[door]** `gameobject` — entry 18895 @ (-242.581, 2159.05, 90.6226) — opened by Deathstalker Adamant / Sorcerer Ashcrombe after Rethilgore (opener=3849/3850)
15. **path Sorcerer Ashcrombe to Razorclaw the Butcher 5** *(optional)* — entry 1 @ (-230.6, 2182.6, 80.2) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
16. **Slavering Worg** *(optional)* — entry 3862 @ (-231.9, 2165.9, 79.8) — courtyard: worg by the door - the courtyard packs are pulled one by one - not crossed
17. **Shadowfang Moonwalker** *(optional)* — entry 3853 @ (-223.4, 2202.7, 79.8) — courtyard: pair west of the fountain
18. **Slavering Worg** *(optional)* — entry 3862 @ (-204, 2184.1, 79.8) — courtyard: worg + moonwalkers east
19. **Haunted Servitor** *(optional)* — entry 3875 @ (-205.2, 2208.9, 79.8) — courtyard: servitor + worg patrol at the fountain
20. **Shadowfang Moonwalker** *(optional)* — entry 3853 @ (-217.1, 2225.2, 79.8) — courtyard: north of the fountain
21. **Shadowfang Moonwalker** *(optional)* — entry 3853 @ (-199.1, 2221, 79.8) — courtyard: moonwalker + worg north-east
22. **Fel Steed** *(optional)* — entry 3864 @ (-223.6, 2245.7, 79.9) — courtyard: fel steeds + moonwalker below Razorclaw
23. **path Sorcerer Ashcrombe to Razorclaw the Butcher 6** *(optional)* — entry 1 @ (-210.3, 2226.3, 79.8) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (a leg of 64 yd of path and the straight line leaves the mesh)
24. **path Sorcerer Ashcrombe to Razorclaw the Butcher 7** *(optional)* — entry 1 @ (-192.1, 2221.4, 80.2) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (a leg of 64 yd of path and the straight line leaves the mesh)
25. **Shadowfang Moonwalker** *(optional)* — entry 3853 @ (-169.5, 2220.7, 80.6) — the way to Razorclaw the Butcher: lone Shadowfang Moonwalker
26. **path Sorcerer Ashcrombe to Razorclaw the Butcher 8** *(optional)* — entry 1 @ (-177.1, 2219.8, 80.1) — path anchor: the way from Sorcerer Ashcrombe to Razorclaw the Butcher (the straight line leaves the mesh)
27. **Haunted Servitor** *(optional)* — entry 3875 @ (-179.1, 2236.5, 76.3) — the way to Razorclaw the Butcher: two Haunted Servitors
28. **Haunted Servitor** *(optional)* — entry 3875 @ (-192.8, 2249.9, 76.3) — the way to Razorclaw the Butcher: lone Haunted Servitor
29. **Razorclaw the Butcher** — entry 3886 @ (-202.6, 2258, 76.3)
30. **Haunted Servitor** *(optional)* — entry 3875 @ (-229.4, 2272.6, 75.1) — the way to Baron Silverlaine: lone Haunted Servitor
31. **Haunted Servitor** *(optional)* — entry 3875 @ (-230.6, 2284.9, 75.1) — the way to Baron Silverlaine: lone Haunted Servitor
32. **Shadowfang Glutton** *(optional)* — entry 3857 @ (-245.4, 2280.5, 75.1) — the way to Baron Silverlaine: two Haunted Servitors and two Shadowfang Gluttons
33. **Haunted Servitor** *(optional)* — entry 3875 @ (-262.1, 2296.8, 75.5) — the way to Baron Silverlaine: two Haunted Servitors and a Shadowfang Glutton
34. **Baron Silverlaine** — entry 3887 @ (-275.3, 2297.4, 76.2)
35. **Shadowfang Keep path Baron Silverlaine to Commander Springvale 1** *(optional)* — entry 1 @ (-266.4, 2287.9, 77.4) — path anchor: the way from Baron Silverlaine to Commander Springvale (the straight line leaves the mesh)
36. **Shadowfang Keep path Baron Silverlaine to Commander Springvale 2** *(optional)* — entry 1 @ (-281.1, 2290.9, 82.5) — path anchor: the way from Baron Silverlaine to Commander Springvale (the straight line leaves the mesh)
37. **Shadowfang Keep path Baron Silverlaine to Commander Springvale 3** *(optional)* — entry 1 @ (-289.2, 2301, 90.8) — path anchor: the way from Baron Silverlaine to Commander Springvale (the straight line leaves the mesh)
38. **Shadowfang Darksoul** *(optional)* — entry 3855 @ (-299, 2295.8, 93.1) — the way to Commander Springvale: lone Shadowfang Darksoul
39. **Shadowfang Keep path Baron Silverlaine to Commander Springvale 4** *(optional)* — entry 1 @ (-297.8, 2283.8, 96.2) — path anchor: the way from Baron Silverlaine to Commander Springvale (the straight line leaves the mesh)
40. **Shadowfang Darksoul** *(optional)* — entry 3855 @ (-273.4, 2273.1, 95.9) — the way to Commander Springvale: two Shadowfang Darksouls
41. **Haunted Servitor** *(optional)* — entry 3875 @ (-250.1, 2262.8, 101) — the hall of Commander Springvale: the Servitor beside the entrance, pulled back down the stairs; stand=-271/2272/95.9
42. **Wailing Guardsman** *(optional)* — entry 3877 @ (-241.7, 2256.1, 101) — the hall of Commander Springvale: the Guardsman in the middle of the hall, pulled from the top of the stairs; stand=-262/2270/98.4
43. **Shadowfang Keep path Baron Silverlaine to Commander Springvale 5** *(optional)* — entry 1 @ (-257.3, 2267.6, 100.9) — path anchor: the way from Baron Silverlaine to Commander Springvale (the straight line leaves the mesh)
44. **Haunted Servitor** *(optional)* — entry 3875 @ (-247.2, 2247.5, 101) — the hall of Commander Springvale: the Servitor on the far side of the hall; stand=-252/2268/100.9
45. **Haunted Servitor** *(optional)* — entry 3875 @ (-257, 2249.6, 101) — the hall of Commander Springvale: the Servitor and the Guardsman beside it; stand=-248/2266/100.9
46. **Wailing Guardsman** *(optional)* — entry 3877 @ (-232.2, 2250.6, 101.9) — the hall of Commander Springvale: the Guardsman in front of the group of the Commander; stand=-254/2268/100.9
47. **Commander Springvale** — entry 4278 @ (-222.6, 2259.4, 102.8)
48. **path Commander Springvale to Odo the Blindwatcher 1** *(optional)* — entry 1 @ (-249.3, 2246.6, 101.2) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (the straight line leaves the mesh)
49. **Wailing Guardsman** *(optional)* — entry 3877 @ (-250.5, 2237.9, 101) — the way to Odo the Blindwatcher: two Wailing Guardsmans
50. **path Commander Springvale to Odo the Blindwatcher 2** *(optional)* — entry 1 @ (-244.3, 2230.6, 97.1) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
51. **path Commander Springvale to Odo the Blindwatcher 3** *(optional)* — entry 1 @ (-234.1, 2231.2, 93.7) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
52. **path Commander Springvale to Odo the Blindwatcher 4** *(optional)* — entry 1 @ (-231.6, 2224.3, 94.4) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
53. **path Commander Springvale to Odo the Blindwatcher 5** *(optional)* — entry 1 @ (-233.9, 2210.4, 97.4) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
54. **path Commander Springvale to Odo the Blindwatcher 6** *(optional)* — entry 1 @ (-251.5, 2165.5, 94) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
55. **path Commander Springvale to Odo the Blindwatcher 7** *(optional)* — entry 1 @ (-248.8, 2155.2, 91.8) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
56. **path Commander Springvale to Odo the Blindwatcher 8** *(optional)* — entry 1 @ (-256.3, 2148.8, 92.5) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
57. **path Commander Springvale to Odo the Blindwatcher 9** *(optional)* — entry 1 @ (-264.4, 2149.7, 95.6) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
58. **path Commander Springvale to Odo the Blindwatcher 10** *(optional)* — entry 1 @ (-269.4, 2143.2, 96.2) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
59. **path Commander Springvale to Odo the Blindwatcher 11** *(optional)* — entry 1 @ (-254.6, 2137.1, 100.1) — path anchor: the way from Commander Springvale to Odo the Blindwatcher (a leg of 162 yd of path and the straight line leaves the mesh)
60. **Odo the Blindwatcher** — entry 4279 @ (-236.7, 2146.1, 100.1)
61. **path Odo the Blindwatcher to Fenrus the Devourer 1** *(optional)* — entry 1 @ (-256.1, 2128.3, 100.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
62. **path Odo the Blindwatcher to Fenrus the Devourer 2** *(optional)* — entry 1 @ (-260, 2115.9, 101.1) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
63. **path Odo the Blindwatcher to Fenrus the Devourer 3** *(optional)* — entry 1 @ (-211.2, 2097.3, 97.5) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
64. **Tormented Officer** *(optional)* — entry 3873 @ (-205.8, 2105.2, 97.4) — the way to Fenrus the Devourer: lone Tormented Officer
65. **Tormented Officer** *(optional)* — entry 3873 @ (-192, 2129.1, 97.5) — the way to Fenrus the Devourer: three Tormented Officers
66. **path Odo the Blindwatcher to Fenrus the Devourer 4** *(optional)* — entry 1 @ (-180.8, 2182.5, 98.4) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 73 yd of path and the straight line leaves the mesh)
67. **path Odo the Blindwatcher to Fenrus the Devourer 5** *(optional)* — entry 1 @ (-179.8, 2183.7, 98) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 73 yd of path and the straight line leaves the mesh)
68. **path Odo the Blindwatcher to Fenrus the Devourer 6** *(optional)* — entry 1 @ (-171.4, 2179.6, 95.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 73 yd of path and the straight line leaves the mesh)
69. **Shadowfang Ragetooth** *(optional)* — entry 3859 @ (-169.7, 2171.7, 94) — the way to Fenrus the Devourer: lone Shadowfang Ragetooth
70. **Shadowfang Ragetooth** *(optional)* — entry 3859 @ (-143.5, 2162.7, 94.1) — the way to Fenrus the Devourer: a Shadowfang Ragetooth and a Son of Arugal
71. **Lupine Horror** *(optional)* — entry 3863 @ (-129.7, 2176.3, 94.1) — the way to Fenrus the Devourer: lone Lupine Horror
72. **path Odo the Blindwatcher to Fenrus the Devourer 7** *(optional)* — entry 1 @ (-136.6, 2170.5, 95.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
73. **Shadowfang Ragetooth** *(optional)* — entry 3859 @ (-149.1, 2174.3, 100) — the way to Fenrus the Devourer: lone Shadowfang Ragetooth
74. **path Odo the Blindwatcher to Fenrus the Devourer 8** *(optional)* — entry 1 @ (-157.7, 2176.8, 102.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
75. **path Odo the Blindwatcher to Fenrus the Devourer 9** *(optional)* — entry 1 @ (-156.9, 2177.5, 102.4) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
76. **path Odo the Blindwatcher to Fenrus the Devourer 10** *(optional)* — entry 1 @ (-153.3, 2187.1, 105.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
77. **Son of Arugal** *(optional)* — entry 2529 @ (-128.1, 2179.1, 112.8) — the way to Fenrus the Devourer: two Lupine Horrors and a Son of Arugal
78. **path Odo the Blindwatcher to Fenrus the Devourer 11** *(optional)* — entry 1 @ (-104.3, 2167.9, 105.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
79. **path Odo the Blindwatcher to Fenrus the Devourer 12** *(optional)* — entry 1 @ (-107.6, 2154.1, 101.8) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
80. **Lupine Horror** *(optional)* — entry 3863 @ (-118.1, 2152.2, 101.6) — the way to Fenrus the Devourer: a Lupine Horror, a Shadowfang Ragetooth and a Son of Arugal
81. **path Odo the Blindwatcher to Fenrus the Devourer 13** *(optional)* — entry 1 @ (-157.7, 2169, 111) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 64 yd of path and the straight line leaves the mesh)
82. **path Odo the Blindwatcher to Fenrus the Devourer 14** *(optional)* — entry 1 @ (-172.6, 2173.6, 109.4) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 64 yd of path and the straight line leaves the mesh)
83. **Son of Arugal** *(optional)* — entry 2529 @ (-172.1, 2180.1, 109.8) — the way to Fenrus the Devourer: lone Son of Arugal
84. **path Odo the Blindwatcher to Fenrus the Devourer 15** *(optional)* — entry 1 @ (-174.4, 2188.4, 112.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (the straight line leaves the mesh)
85. **Shadowfang Ragetooth** *(optional)* — entry 3859 @ (-181.3, 2189.6, 113.5) — the way to Fenrus the Devourer: lone Shadowfang Ragetooth
86. **path Odo the Blindwatcher to Fenrus the Devourer 16** *(optional)* — entry 1 @ (-183.3, 2177.8, 117.1) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
87. **path Odo the Blindwatcher to Fenrus the Devourer 17** *(optional)* — entry 1 @ (-181.5, 2176.5, 117.8) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
88. **path Odo the Blindwatcher to Fenrus the Devourer 18** *(optional)* — entry 1 @ (-173.1, 2178.4, 119.6) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
89. **path Odo the Blindwatcher to Fenrus the Devourer 19** *(optional)* — entry 1 @ (-174.6, 2188.8, 122.2) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
90. **path Odo the Blindwatcher to Fenrus the Devourer 20** *(optional)* — entry 1 @ (-179.6, 2189.9, 123.2) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
91. **path Odo the Blindwatcher to Fenrus the Devourer 21** *(optional)* — entry 1 @ (-183.3, 2188.3, 124.3) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
92. **path Odo the Blindwatcher to Fenrus the Devourer 22** *(optional)* — entry 1 @ (-182.3, 2176.5, 127.6) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
93. **path Odo the Blindwatcher to Fenrus the Devourer 23** *(optional)* — entry 1 @ (-169, 2181.9, 129.4) — path anchor: the way from Odo the Blindwatcher to Fenrus the Devourer (a leg of 95 yd of path and the straight line leaves the mesh)
94. **Fenrus the Devourer** — entry 4274 @ (-135.6, 2168.7, 128.8)
95. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 1** *(optional)* — entry 1 @ (-122.9, 2164.2, 129.2) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
96. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 2** *(optional)* — entry 1 @ (-119.7, 2171.7, 130.2) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
97. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 3** *(optional)* — entry 1 @ (-119.9, 2183.6, 131.6) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
98. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 4** *(optional)* — entry 1 @ (-123.2, 2190.6, 132.6) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
99. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 5** *(optional)* — entry 1 @ (-129.8, 2197.4, 133.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
100. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 6** *(optional)* — entry 1 @ (-148.8, 2202.1, 136.2) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
101. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 7** *(optional)* — entry 1 @ (-167.2, 2188.7, 138.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
102. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 8** *(optional)* — entry 1 @ (-168.7, 2187.9, 138.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
103. **Shadowfang Keep path Fenrus the Devourer to Wolf Master Nandos 9** *(optional)* — entry 1 @ (-166.5, 2181.6, 138.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
104. **path Fenrus the Devourer to Wolf Master Nandos 10** *(optional)* — entry 1 @ (-143.7, 2185.5, 138.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
105. **path Fenrus the Devourer to Wolf Master Nandos 11** *(optional)* — entry 1 @ (-132.6, 2180, 138.9) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
106. **path Fenrus the Devourer to Wolf Master Nandos 12** *(optional)* — entry 1 @ (-131.6, 2167.3, 138.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
107. **path Fenrus the Devourer to Wolf Master Nandos 13** *(optional)* — entry 1 @ (-122.2, 2164.2, 139.1) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
108. **path Fenrus the Devourer to Wolf Master Nandos 14** *(optional)* — entry 1 @ (-120.8, 2184.4, 142.2) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
109. **path Fenrus the Devourer to Wolf Master Nandos 15** *(optional)* — entry 1 @ (-122.8, 2189.3, 143.2) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
110. **path Fenrus the Devourer to Wolf Master Nandos 16** *(optional)* — entry 1 @ (-135.7, 2201.1, 146.3) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
111. **path Fenrus the Devourer to Wolf Master Nandos 17** *(optional)* — entry 1 @ (-142.3, 2202.4, 147.6) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
112. **path Fenrus the Devourer to Wolf Master Nandos 18** *(optional)* — entry 1 @ (-159.6, 2198.2, 150.6) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
113. **path Fenrus the Devourer to Wolf Master Nandos 19** *(optional)* — entry 1 @ (-167.4, 2188.3, 152) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
114. **path Fenrus the Devourer to Wolf Master Nandos 20** *(optional)* — entry 1 @ (-170.3, 2182.6, 152.1) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
115. **path Fenrus the Devourer to Wolf Master Nandos 21** *(optional)* — entry 1 @ (-148.1, 2174, 155.8) — path anchor: the way from Fenrus the Devourer to Wolf Master Nandos (a leg of 265 yd of path and the straight line leaves the mesh)
116. **Slavering Worg** *(optional)* — entry 3862 @ (-139.4, 2182.9, 155.8) — the way to Wolf Master Nandos: lone Slavering Worg
117. **Wolf Master Nandos** — entry 3927 @ (-120.7, 2162, 155.8) — kills opens Arugal's door
118. **Shadowfang Keep path Wolf Master Nandos to Archmage Arugal 1** *(optional)* — entry 1 @ (-110.2, 2157.1, 156.1) — path anchor: the way from Wolf Master Nandos to Archmage Arugal (the straight line leaves the mesh)
119. **Shadowfang Keep path Wolf Master Nandos to Archmage Arugal 2** *(optional)* — entry 1 @ (-116.2, 2136.8, 145.2) — path anchor: the way from Wolf Master Nandos to Archmage Arugal (the straight line leaves the mesh)
120. **Son of Arugal** *(optional)* — entry 2529 @ (-106.9, 2133.2, 145) — the way to Archmage Arugal: lone Son of Arugal
121. **Son of Arugal** *(optional)* — entry 2529 @ (-90.2, 2131.4, 145) — the way to Archmage Arugal: lone Son of Arugal
122. **Son of Arugal** *(optional)* — entry 2529 @ (-94.9, 2150.4, 145) — the way to Archmage Arugal: lone Son of Arugal
123. **Shadowfang Keep path Wolf Master Nandos to Archmage Arugal 3** *(optional)* — entry 1 @ (-82.6, 2140.7, 148.5) — path anchor: the way from Wolf Master Nandos to Archmage Arugal (the straight line leaves the mesh)
124. **Archmage Arugal** — entry 4275 @ (-76.8, 2152.4, 155.8)
### Blackfathom Deeps (LFD 10, map 48)

1. **Blackfathom Deeps path entrance to Ghamoo-ra 1** *(optional)* — entry 1 @ (-268.0, 74.0, -57.3) — path anchor: before the pool on the way to Ghamoo-ra
2. **Blackfathom Deeps path entrance to Ghamoo-ra 2** *(optional)* — entry 1 @ (-300.0, 104.0, -52.4) — path anchor: the shore on the far side of the pool; without it a path from the bottom of the pool ends in a blind corner
3. **Blackfathom Deeps path entrance to Ghamoo-ra 3** *(optional)* — entry 1 @ (-336.0, 131.0, -49.5) — path anchor: the way to Ghamoo-ra along the shore
4. **Blackfathom Deeps path entrance to Ghamoo-ra 4** *(optional)* — entry 1 @ (-377.0, 159.0, -55.9) — path anchor: the way to Ghamoo-ra along the shore
5. **Ghamoo-ra** — entry 4887 @ (-442.4, 211.8, -52.6)
6. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-495.4, 213.3, -59.6) — the way to Gelihast: lone Blackfathom Myrmidon
7. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 1** *(optional)* — entry 1 @ (-497.8, 212.5, -56.0) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
8. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 2** *(optional)* — entry 1 @ (-553.3, 216.0, -56.0) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
9. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-608.1, 229.2, -51.2) — the way to Gelihast: lone Blackfathom Myrmidon
10. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 3** *(optional)* — entry 1 @ (-608.2, 219.0, -50.3) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
11. **Blackfathom Deeps path Ghamoo-ra to Gelihast 1** *(optional)* — entry 1 @ (-617.8, 216.6, -51.1) — path anchor: the way from Ghamoo-ra to Gelihast (the straight line leaves the mesh)
12. **Fallenroot Shadowstalker** *(optional)* — entry 4798 @ (-618.4, 187.8, -53.3) — the way to Gelihast: lone Fallenroot Shadowstalker
13. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 4** *(optional)* — entry 1 @ (-627.4, 170.6, -54.4) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
14. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-630.7, 144.2, -58.1) — the way to Gelihast: two Blackfathom Sea Witches and a Fallenroot Shadowstalker
15. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-635.4, 121.6, -58) — the way to Gelihast: two Blackfathom Sea Witches
16. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 5** *(optional)* — entry 1 @ (-628.6, 116.7, -56.6) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
17. **Fallenroot Shadowstalker** *(optional)* — entry 4798 @ (-607.3, 47.8, -55) — the way to Gelihast: the Shadowstalker at the north edge of the Fallenroot camp; pulled back up the tunnel; stand=-621/71/-55.4; fight=spot
18. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-590.1, 49.9, -52) — the way to Gelihast: two Blackfathom Myrmidons; pulled from the north of the Fallenroot camp; stand=-615/64/-55.2; fight=spot
19. **Fallenroot Hellcaller** *(optional)* — entry 4799 @ (-612.9, 33.4, -52.7) — the way to Gelihast: a Fallenroot Hellcaller and a Shadowstalker; pulled from the north; stand=-614/59/-55.4; fight=spot
20. **Fallenroot Shadowstalker** *(optional)* — entry 4798 @ (-602.9, 22.9, -50.4) — the way to Gelihast: the last Shadowstalker of the Fallenroot camp; stand=-603/31/-51.5; fight=spot
21. **Blackfathom Deeps path Ghamoo-ra to Gelihast 3** *(optional)* — entry 1 @ (-585.8, 34.1, -51) — path anchor: the way from Ghamoo-ra to Gelihast (the straight line leaves the mesh)
22. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 7** *(optional)* — entry 1 @ (-576.6, 23.1, -47.4) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
23. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-544.4, -3, -42) — the way to Gelihast: lone Blackfathom Sea Witch
24. **Blackfathom Deeps path Ghamoo-ra to Gelihast dry 8** *(optional)* — entry 1 @ (-527.0, 0.5, -40.4) — path anchor: the dry way round; the straight way crosses water to the Sarevess ledge
25. **Blackfathom Deeps path Ghamoo-ra to Gelihast 4** *(optional)* — entry 1 @ (-494.2, -0.7, -45.2) — path anchor: the way from Ghamoo-ra to Gelihast (the straight line leaves the mesh)
26. **Blindlight Muckdweller** *(optional)* — entry 4819 @ (-461, 9, -48) — the way to Gelihast: two Muckdwellers at the west edge of the murloc camp; the camp is cleared from the west one group at a time; stand=-477/6/-46.6; fight=spot
27. **Blindlight Oracle** *(optional)* — entry 4820 @ (-436.2, 20.9, -48) — the way to Gelihast: lone Blindlight Oracle in the murloc camp; stand=-462/15/-46.9; fight=spot
28. **Blindlight Oracle** *(optional)* — entry 4820 @ (-429, 4.9, -48) — the way to Gelihast: two Blindlight Oracles in the south of the murloc camp; stand=-455/8/-47.3; fight=spot
29. **Blindlight Muckdweller** *(optional)* — entry 4819 @ (-423, 25, -48.1) — the way to Gelihast: lone Muckdweller in the middle of the murloc camp; stand=-443/7/-47.4; fight=spot
30. **Blindlight Oracle** *(optional)* — entry 4820 @ (-406.9, 26.5, -48.4) — the way to Gelihast: the group beside Gelihast; stand=-429/9/-47.4; fight=spot
31. **Blindlight Oracle** *(optional)* — entry 4820 @ (-435.8, 38.4, -48.3) — the way to Gelihast: lone Blindlight Oracle in the north of the murloc camp; stand=-448/26/-46.2; fight=spot
32. **Lady Sarevess** **[UNSUPPORTED]** — entry 4831 (no static spawn) — not walked: her ledge is across a water pool
33. **Gelihast** — entry 6243 @ (-412.7, 40.9, -48.1) — pulled out after the murloc camp is cleared; stand=-438/38/-47.2
34. **Blackfathom Deeps path Gelihast to Lorgus Jett 1** *(optional)* — entry 1 @ (-489.2, -0.3, -46.1) — path anchor: the way from Gelihast to Lorgus Jett (a leg of 61 yd of path)
35. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-518.2, -9.5, -43.2) — the way to Lorgus Jett: lone Blackfathom Sea Witch
36. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-511.1, -33.2, -43) — the way to Lorgus Jett: a Blackfathom Myrmidon and a Blackfathom Sea Witch
37. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-505.3, -53.1, -42.1) — the way to Lorgus Jett: two Blackfathom Myrmidons and a Fallenroot Hellcaller
38. **Blackfathom Deeps path Gelihast to Lorgus Jett 1** *(optional)* — entry 1 @ (-503.4, -74.4, -43.4) — path anchor: the way from Gelihast to Lorgus Jett (the straight line leaves the mesh)
39. **Fallenroot Shadowstalker** *(optional)* — entry 4798 @ (-487.4, -86, -42.7) — the way to Lorgus Jett: Fallenroot Shadowstalker with others close by
40. **Lorgus Jett** — entry 12902 @ (-474.2, -86.9, -39.9) — 3 possible spawns
41. **Baron Aquanis** *(optional)* `script` — entry 12876 (no static spawn) — quest summon
42. **Old Serra'kis** **[UNSUPPORTED]** — entry 4830 (no static spawn) — not walked: 19 yd under water
43. **Blackfathom Deeps path Lorgus Jett to Twilight Lord Kelris 1** *(optional)* — entry 1 @ (-498.7, -81.4, -43.4) — path anchor: the way from Lorgus Jett to Twilight Lord Kelris (a leg of 89 yd of path and the straight line leaves the mesh)
44. **Blackfathom Deeps path Lorgus Jett to Twilight Lord Kelris 2** *(optional)* — entry 1 @ (-518.9, -51.5, -39.6) — path anchor: the way from Lorgus Jett to Twilight Lord Kelris (a leg of 89 yd of path and the straight line leaves the mesh)
45. **Fallenroot Shadowstalker** *(optional)* — entry 4798 @ (-546.5, -49.8, -38.5) — the way to Twilight Lord Kelris: a Fallenroot Hellcaller and a Fallenroot Shadowstalker
46. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-580.1, -37, -33.1) — the way to Twilight Lord Kelris: two Blackfathom Sea Witches
47. **Blackfathom Deeps path Lorgus Jett to Kelris 1** *(optional)* — entry 1 @ (-615.2, -25.5, -23.3) — path anchor: Lorgus Jett to Twilight Lord Kelris
48. **Blackfathom Myrmidon** *(optional)* — entry 4807 @ (-657.6, -14, -18.2) — the way to Twilight Lord Kelris: lone Blackfathom Myrmidon
49. **Blackfathom Sea Witch** *(optional)* — entry 4805 @ (-666.4, 6, -22.9) — the way to Twilight Lord Kelris: a Blackfathom Sea Witch and a Fallenroot Hellcaller
50. **Blackfathom Deeps path Lorgus Jett to Kelris 2** *(optional)* — entry 1 @ (-665.0, 3.0, -21.0) — path anchor: Lorgus Jett to Twilight Lord Kelris
51. **Blackfathom Deeps path Lorgus Jett to Twilight Lord Kelris 3** *(optional)* — entry 1 @ (-676.5, 19.3, -27.8) — path anchor: the way from Lorgus Jett to Twilight Lord Kelris (the straight line leaves the mesh)
52. **Fallenroot Hellcaller** *(optional)* — entry 4799 @ (-689, 24.1, -30.6) — the way to Twilight Lord Kelris: two Fallenroot Hellcallers
53. **Blackfathom Deeps path Lorgus Jett to Kelris 3** *(optional)* — entry 1 @ (-712.9, 30.3, -30.0) — path anchor: Lorgus Jett to Twilight Lord Kelris
54. **Blackfathom Deeps path Lorgus Jett to Twilight Lord Kelris 4** *(optional)* — entry 1 @ (-725, 24.2, -29.8) — path anchor: the way from Lorgus Jett to Twilight Lord Kelris (the straight line leaves the mesh)
55. **Twilight Reaver** *(optional)* — entry 4810 @ (-725.6, 5.9, -29.9) — the way to Twilight Lord Kelris: Twilight Reaver with others close by
56. **Twilight Reaver** *(optional)* — entry 4810 @ (-744.6, 7.9, -29.9) — the way to Twilight Lord Kelris: a Twilight Aquamancer and a Twilight Reaver
57. **Twilight Loreseeker** *(optional)* — entry 4812 @ (-764.6, -54.1, -29.8) — the way to Twilight Lord Kelris: a Twilight Loreseeker and an Aquamancer at the first turn of the gallery; pulled back round the corner, away from the pool below the gallery; stand=-748/-58/-30; fight=spot
58. **Twilight Loreseeker** *(optional)* — entry 4812 @ (-801.9, -59.9, -29.6) — the way to Twilight Lord Kelris: the group of Loreseekers with an Aquamancer and a Reaver; pulled back along the gallery; stand=-778/-63/-29.8; fight=spot
59. **Twilight Aquamancer** *(optional)* — entry 4811 @ (-816.2, -55.4, -29.6) — the way to Twilight Lord Kelris: two Twilight Aquamancers at the gallery corner; stand=-804/-48/-29.7; fight=spot
60. **Twilight Loreseeker** *(optional)* — entry 4812 @ (-818, -75.3, -29.6) — the way to Twilight Lord Kelris: two Twilight Loreseekers; pulled back to the gallery corner; stand=-819/-60/-29.3; fight=spot
61. **Twilight Shadowmage** *(optional)* — entry 4813 @ (-813.1, -99.3, -25.7) — the way to Twilight Lord Kelris: a Twilight Shadowmage and an Elementalist; pulled up out of the temple; stand=-817/-72/-29.3; fight=spot
62. **Twilight Shadowmage** *(optional)* — entry 4813 @ (-799.3, -108.7, -25.8) — the way to Twilight Lord Kelris: the Twilight Shadowmage on the east side of the hall; pulled to the end of the causeway; stand=-819/-104/-25.8; fight=spot
63. **Twilight Elementalist** *(optional)* — entry 4814 @ (-838, -108.3, -25.8) — the way to Twilight Lord Kelris: the Elementalist on the west side; pulled to the end of the causeway; stand=-820/-105/-25.8; fight=spot
64. **Twilight Elementalist** *(optional)* — entry 4814 @ (-789.7, -124.7, -25.8) — the way to Twilight Lord Kelris: the Elementalist on the east side; pulled from the causeway; stand=-809/-105/-25.6; fight=spot
65. **Twilight Elementalist** *(optional)* — entry 4814 @ (-805.6, -127.7, -25.8) — the way to Twilight Lord Kelris: lone Twilight Elementalist; pulled to the causeway; stand=-803/-106/-25.8; fight=spot
66. **Twilight Shadowmage** *(optional)* — entry 4813 @ (-819.5, -132.7, -25.8) — the way to Twilight Lord Kelris: lone Twilight Shadowmage before the altar; stand=-818/-117/-25.3; fight=spot
67. **Twilight Elementalist** *(optional)* — entry 4814 @ (-833, -131.7, -25.8) — the way to Twilight Lord Kelris: a Twilight Elementalist west of the altar; stand=-818/-117/-25.3; fight=spot
68. **Twilight Lord Kelris** — entry 4832 @ (-818.8, -155.6, -25.8) — pulled after the room around the altar is cleared; stand=-818/-132/-25.6
69. **Fire of Aku'mai 1** `gameobject` — entry 21118 @ (-813.5, -158.5, -24.5) — brazier; summons its wave
70. **Fire of Aku'mai 2** `gameobject` — entry 21119 @ (-813.6, -170.5, -24.5) — brazier; summons its wave
71. **Fire of Aku'mai 3** `gameobject` — entry 21120 @ (-824.0, -170.4, -24.5) — brazier; summons its wave
72. **Fire of Aku'mai 4** `gameobject` — entry 21121 @ (-823.9, -158.5, -24.5) — brazier; summons its wave
73. **Blackfathom Deeps path Twilight Lord Kelris to Aku'mai 1** *(optional)* — entry 1 @ (-822.6, -167.4, -23.3) — path anchor: the way from Twilight Lord Kelris to Aku'mai (a leg of 69 yd of path and the straight line leaves the mesh)
74. **Portal of Aku'mai** **[door]** `gameobject` — entry 21117 @ (-818.4, -200.6, -25.8) — opens when all four waves are dead
75. **Blackfathom Deeps path Twilight Lord Kelris to Aku'mai 2** *(optional)* — entry 1 @ (-818.7, -201.8, -25.6) — path anchor: the way from Twilight Lord Kelris to Aku'mai (a leg of 69 yd of path and the straight line leaves the mesh)
76. **Aku'mai Snapjaw** *(optional)* — entry 4825 @ (-829.4, -220, -25.8) — the way to Aku'mai: lone Aku'mai Snapjaw
77. **Aku'mai Snapjaw** *(optional)* — entry 4825 @ (-828.8, -253, -26.2) — the way to Aku'mai: lone Aku'mai Snapjaw
78. **Blackfathom Deeps path Altar candles to Aku'mai 1** *(optional)* — entry 1 @ (-835.4, -269.8, -26.1) — path anchor: the way from Altar candles to Aku'mai (a leg of 106 yd of path and the straight line leaves the mesh)
79. **Blackfathom Deeps path Altar candles to Aku'mai 2** *(optional)* — entry 1 @ (-838, -313, -32.6) — path anchor: the way from Altar candles to Aku'mai (a leg of 106 yd of path and the straight line leaves the mesh)
80. **Aku'mai Snapjaw** *(optional)* — entry 4825 @ (-840.9, -356.6, -33.8) — the way to Aku'mai: lone Aku'mai Snapjaw
81. **Aku'mai Snapjaw** *(optional)* — entry 4825 @ (-852.5, -407.6, -34) — the way to Aku'mai: lone Aku'mai Snapjaw
82. **Blackfathom Deeps path Altar candles to Aku'mai 3** *(optional)* — entry 1 @ (-857.7, -419.7, -33.3) — path anchor: the way from Altar candles to Aku'mai (the straight line leaves the mesh)
83. **Aku'mai** — entry 4829 @ (-848.4, -453.9, -33.9) — last boss
### Stormwind Stockade (LFD 12, map 34)

1. **Targorr the Dread** — entry 1696 @ (159.6, 1.3, -25.6) — variable cell
2. **Defias Captive** *(optional)* — entry 1707 @ (140.3, 3.1, -25.5) — the way to Kam Deepfury: lone Defias Captive
3. **Stormwind Stockade path Targorr the Dread to Kam Deepfury 1** *(optional)* — entry 1 @ (130.3, -2.3, -25.3) — path anchor: the way from Targorr the Dread to Kam Deepfury (a leg of 60 yd of path and the straight line leaves the mesh)
4. **Stormwind Stockade path Targorr the Dread to Kam Deepfury 2** *(optional)* — entry 1 @ (127.8, -42.2, -33.8) — path anchor: the way from Targorr the Dread to Kam Deepfury (a leg of 60 yd of path and the straight line leaves the mesh)
5. **Defias Inmate** *(optional)* — entry 1708 @ (117.7, -45.9, -34.8) — the way to Kam Deepfury: lone Defias Inmate
6. **Defias Convict** *(optional)* — entry 1711 @ (129.7, -47.4, -33.9) — the way to Kam Deepfury: two Defias Convicts and a Defias Insurgent
7. **Defias Inmate** *(optional)* — entry 1708 @ (123.4, -61.7, -33.9) — the way to Kam Deepfury: a Defias Convict and a Defias Inmate
8. **Stormwind Stockade path Targorr the Dread to Kam Deepfury 3** *(optional)* — entry 1 @ (125.3, -66.6, -33.8) — path anchor: the way from Targorr the Dread to Kam Deepfury (the straight line leaves the mesh)
9. **Kam Deepfury** — entry 1666 @ (142.6, -71.9, -34.9) — variable cell
10. **Stormwind Stockade path Kam Deepfury to Hamhock 1** *(optional)* — entry 1 @ (124.6, -67.1, -33.8) — path anchor: the way from Kam Deepfury to Hamhock (the straight line leaves the mesh)
11. **Defias Inmate** *(optional)* — entry 1708 @ (114.6, -86.4, -33.9) — the way to Hamhock: lone Defias Inmate
12. **Hamhock** — entry 1717 @ (105.5, -105.8, -35.1) — east/right wing
13. **Bazil Thredd** — entry 1716 @ (89.6, -136.9, -33.9) — beyond Hamhock, east wing
14. **Stormwind Stockade path Bazil Thredd to Dextren Ward 1** *(optional)* — entry 1 @ (111.8, -93.3, -33.5) — path anchor: the way from Bazil Thredd to Dextren Ward (a leg of 169 yd of path and the straight line leaves the mesh)
15. **Stormwind Stockade path Bazil Thredd to Dextren Ward 2** *(optional)* — entry 1 @ (122.6, -66.7, -33.8) — path anchor: the way from Bazil Thredd to Dextren Ward (a leg of 169 yd of path and the straight line leaves the mesh)
16. **Stormwind Stockade path Bazil Thredd to Dextren Ward 3** *(optional)* — entry 1 @ (127.6, -42.9, -33.8) — path anchor: the way from Bazil Thredd to Dextren Ward (a leg of 169 yd of path and the straight line leaves the mesh)
17. **Stormwind Stockade path Bazil Thredd to Dextren Ward 4** *(optional)* — entry 1 @ (125.3, -0.4, -25.5) — path anchor: the way from Bazil Thredd to Dextren Ward (a leg of 169 yd of path and the straight line leaves the mesh)
18. **Defias Convict** *(optional)* — entry 1711 @ (129.4, 21.7, -29.2) — the way to Dextren Ward: lone Defias Convict
19. **Defias Captive** *(optional)* — entry 1707 @ (131.2, 40.9, -33.9) — the way to Dextren Ward: a Defias Captive and a Defias Inmate
20. **Stormwind Stockade path Bazil Thredd to Dextren Ward 5** *(optional)* — entry 1 @ (134.6, 64.1, -33.8) — path anchor: the way from Bazil Thredd to Dextren Ward (the straight line leaves the mesh)
21. **Defias Captive** *(optional)* — entry 1707 @ (148.4, 65.1, -34.8) — the way to Dextren Ward: lone Defias Captive
22. **Defias Captive** *(optional)* — entry 1707 @ (134.1, 71, -33.9) — the way to Dextren Ward: lone Defias Captive
23. **Defias Inmate** *(optional)* — entry 1708 @ (142, 84.1, -33.9) — the way to Dextren Ward: lone Defias Inmate
24. **Defias Captive** *(optional)* — entry 1707 @ (148.5, 103.2, -35.2) — the way to Dextren Ward: two Defias Captives and two Defias Inmates
25. **Dextren Ward** — entry 1663 @ (166.8, 134.8, -33.9) — end of west/left wing
26. **Stormwind Stockade path Dextren Ward to Bruegal Ironknuckle 1** *(optional)* — entry 1 @ (142.8, 89.9, -33.8) — path anchor: the way from Dextren Ward to Bruegal Ironknuckle (a leg of 125 yd of path and the straight line leaves the mesh)
27. **Stormwind Stockade path Dextren Ward to Bruegal Ironknuckle 2** *(optional)* — entry 1 @ (131.4, 44.8, -33.7) — path anchor: the way from Dextren Ward to Bruegal Ironknuckle (a leg of 125 yd of path and the straight line leaves the mesh)
28. **Bruegal Ironknuckle** *(optional)* — entry 1720 @ (160.1, 45.7, -34.8) — rare
### Gnomeregan (LFD 14, map 90)

1. **Gnomeregan path entrance tunnel** *(optional)* — entry 1 @ (-404.9, 43.3, -154.8) — path anchor: first leg of the way from the entrance to the west tunnel
2. **Irradiated Pillager** *(optional)* — entry 6329 @ (-397.2, 50.2, -154.7) — the way to Blastmaster Emi Shortfuse: lone Irradiated Pillager
3. **Irradiated Pillager** *(optional)* — entry 6329 @ (-410.2, 39.5, -154.7) — the way to Blastmaster Emi Shortfuse: lone Irradiated Pillager
4. **Caverndeep Burrower** *(optional)* — entry 6206 @ (-451.3, 40.4, -154.7) — the way to Blastmaster Emi Shortfuse: a Caverndeep Burrower and an Irradiated Pillager
5. **Irradiated Pillager** *(optional)* — entry 6329 @ (-472.1, 43.8, -154.7) — the way to Blastmaster Emi Shortfuse: lone Irradiated Pillager
6. **Gnomeregan path west tunnel** *(optional)* — entry 1 @ (-465.4, 44.8, -154.7) — path anchor: west end of the entrance tunnel; the side corridor to Emi branches south from here
7. **path Gnomeregan path west tunnel to Blastmaster Emi Shortfuse 1** *(optional)* — entry 1 @ (-480, 50.3, -155.6) — path anchor: the way from Gnomeregan path west tunnel to Blastmaster Emi Shortfuse (the straight line leaves the mesh)
8. **Caverndeep Burrower** *(optional)* — entry 6206 @ (-499.7, 43.3, -156.4) — the way to Blastmaster Emi Shortfuse: lone Caverndeep Burrower
9. **Irradiated Pillager** *(optional)* — entry 6329 @ (-524.1, 17.9, -156.4) — the way to Blastmaster Emi Shortfuse: lone Irradiated Pillager
10. **Gnomeregan path side corridor north** *(optional)* — entry 1 @ (-522.2, 14.1, -156.5) — path anchor: north end of the side corridor to Emi
11. **path Gnomeregan pat to Blastmaster Em 1** *(optional)* — entry 1 @ (-533.2, -6.1, -156.3) — path anchor: the way from Gnomeregan path side corridor north to Blastmaster Emi Shortfuse (a leg of 96 yd of path and the straight line leaves the mesh)
12. **path Gnomeregan pat to Blastmaster Em 2** *(optional)* — entry 1 @ (-535, -65.7, -150) — path anchor: the way from Gnomeregan path side corridor north to Blastmaster Emi Shortfuse (a leg of 96 yd of path and the straight line leaves the mesh)
13. **Gnomeregan path side corridor middle** *(optional)* — entry 1 @ (-528.4, -77.1, -153.2) — path anchor: middle of the side corridor to Emi
14. **Gnomeregan path side corridor south** *(optional)* — entry 1 @ (-516.4, -118.2, -156.1) — path anchor: south end of the side corridor; Emi stands 20 yd on
15. **Blastmaster Emi Shortfuse** **[event]** — entry 7998 @ (-514.9, -138.5, -152.4) — Grubbis event: a player takes her gossip option and Emi walks the corridor north with waves from both sides; Grubbis comes with the last wave (script-spawned)
16. **Grubbis** **[event]** `script` — entry 7361 (no static spawn)
17. **path Blastmaster Emi Shortfuse to Electrocutioner 6000 1** *(optional)* — entry 1 @ (-517.1, -108.5, -154.6) — path anchor: the way from Blastmaster Emi Shortfuse to Electrocutioner 6000 (a leg of 106 yd of path and the straight line leaves the mesh)
18. **path Blastmaster Emi Shortfuse to Electrocutioner 6000 2** *(optional)* — entry 1 @ (-535, -66.1, -150) — path anchor: the way from Blastmaster Emi Shortfuse to Electrocutioner 6000 (a leg of 106 yd of path and the straight line leaves the mesh)
19. **Gnomeregan path side corridor way back** *(optional)* — entry 1 @ (-533.4, -36.7, -153.2) — path anchor: the way back from Emi up the side corridor (a shorter leg for the pathfinder than the walk straight back to the junction)
20. **Gnomeregan path Grubbis to Electrocutioner 6000 1** *(optional)* — entry 1 @ (-532.2, -5.9, -155.5) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 118 yd of path and the straight line leaves the mesh)
21. **Gnomeregan path Grubbis to Electrocutioner 6000 2** *(optional)* — entry 1 @ (-525.3, 18.9, -156.3) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 118 yd of path and the straight line leaves the mesh)
22. **Gnomeregan path Grubbis to Electrocutioner 6000 3** *(optional)* — entry 1 @ (-494.4, 55.7, -156.4) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 118 yd of path and the straight line leaves the mesh)
23. **Irradiated Pillager** *(optional)* — entry 6329 @ (-497, 67.8, -154.7) — the way to Electrocutioner 6000: lone Irradiated Pillager
24. **Gnomeregan path tunnel junction** *(optional)* — entry 1 @ (-497, 56.6, -157) — path anchor: where the side corridor meets the entrance tunnel; the long walk north starts here
25. **Gnomeregan path Grubbis to Electrocutioner 6000 4** *(optional)* — entry 1 @ (-503.1, 81.5, -154.7) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 60 yd of path)
26. **Irradiated Pillager** *(optional)* — entry 6329 @ (-507.7, 110.8, -154.7) — the way to Electrocutioner 6000: two Irradiated Pillagers and a Caverndeep Burrower
27. **Irradiated Pillager** *(optional)* — entry 6329 @ (-500.5, 145.5, -154.6) — the way to Electrocutioner 6000: lone Irradiated Pillager
28. **Gnomeregan path north corridor** *(optional)* — entry 1 @ (-503.4, 145.4, -154.7) — path anchor: north corridor above the ramp
29. **Gnomeregan path Grubbis to Electrocutioner 6000 5** *(optional)* — entry 1 @ (-494.5, 152.3, -154.5) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
30. **Gnomeregan path Grubbis to Electrocutioner 6000 6** *(optional)* — entry 1 @ (-494.1, 160.1, -154.5) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
31. **Irradiated Pillager** *(optional)* — entry 6329 @ (-506.6, 182.6, -155.2) — the way to Electrocutioner 6000: lone Irradiated Pillager
32. **Gnomeregan path Grubbis to Electrocutioner 6000 7** *(optional)* — entry 1 @ (-499.9, 193.3, -155.2) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 96 yd of path and the straight line leaves the mesh)
33. **Gnomeregan path Grubbis to Electrocutioner 6000 8** *(optional)* — entry 1 @ (-491.8, 202.4, -159.8) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 96 yd of path and the straight line leaves the mesh)
34. **Gnomeregan path Grubbis to Electrocutioner 6000 9** *(optional)* — entry 1 @ (-499.8, 226.9, -174) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 96 yd of path and the straight line leaves the mesh)
35. **Holdout Warrior** *(optional)* — entry 6391 @ (-526.8, 202.1, -193.6) — the way to Electrocutioner 6000: lone Holdout Warrior
36. **Gnomeregan path ramp foot** *(optional)* — entry 1 @ (-520.6, 201.7, -192.2) — path anchor: foot of the spiral ramp that leads down to the gear hall (the ramp winds out and back; the path is more than twice the straight line)
37. **Holdout Warrior** *(optional)* — entry 6391 @ (-543.7, 167.1, -193.7) — the way to Electrocutioner 6000: two Holdout Warriors
38. **Gnomeregan path Grubbis to Electrocutioner 6000 10** *(optional)* — entry 1 @ (-551.3, 149.3, -201.9) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
39. **Irradiated Pillager** *(optional)* — entry 6329 @ (-546.1, 137.8, -202.1) — the way to Electrocutioner 6000: two Irradiated Pillagers
40. **Gnomeregan path gear hall west** *(optional)* — entry 1 @ (-546.2, 142.1, -202.2) — path anchor: west side of the gear hall
41. **Gnomeregan path Grubbis to Electrocutioner 6000 11** *(optional)* — entry 1 @ (-530.4, 114.1, -204.4) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 63 yd of path and the straight line leaves the mesh)
42. **Gnomeregan path gear hall east** *(optional)* — entry 1 @ (-507.8, 95.8, -208.3) — path anchor: east side of the gear hall
43. **Corrosive Lurker** *(optional)* — entry 6219 @ (-491.2, 82.4, -206.4) — the way to Electrocutioner 6000: lone Corrosive Lurker
44. **Irradiated Horror** *(optional)* — entry 6220 @ (-472.2, 67.7, -208.5) — the way to Electrocutioner 6000: lone Irradiated Horror
45. **Viscous Fallout** *(optional)* — entry 7079 @ (-471.4, 48.5, -208) — Hall of Gears
46. **Irradiated Slime** *(optional)* — entry 6218 @ (-456.8, 92.3, -210) — the way to Electrocutioner 6000: lone Irradiated Slime
47. **Irradiated Horror** *(optional)* — entry 6220 @ (-452.9, 118.5, -210.3) — the way to Electrocutioner 6000: lone Irradiated Horror
48. **Gnomeregan path gear hall north** *(optional)* — entry 1 @ (-453.2, 134.2, -209.9) — path anchor: the hall leads north towards the sentry halls
49. **Irradiated Horror** *(optional)* — entry 6220 @ (-445, 174.4, -208.7) — the way to Electrocutioner 6000: lone Irradiated Horror
50. **Mobile Alert System** *(optional)* — entry 7849 @ (-446.1, 224.4, -207.9) — the way to Electrocutioner 6000: lone Mobile Alert System
51. **Gnomeregan path sentry hall south** *(optional)* — entry 1 @ (-448, 214.8, -207.9) — path anchor: south end of the sentry halls
52. **Gnomeregan path Grubbis to Electrocutioner 6000 12** *(optional)* — entry 1 @ (-448.3, 242.7, -207.8) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
53. **Mechanized Sentry** *(optional)* — entry 6233 @ (-455, 257.6, -207.8) — the way to Electrocutioner 6000: two Mechanized Sentrys
54. **Leprous Defender** *(optional)* — entry 6223 @ (-468, 262.7, -207.8) — the way to Electrocutioner 6000: a Leprous Defender and a Mechanized Sentry
55. **Gnomeregan path sentry hall north** *(optional)* — entry 1 @ (-468.4, 264.9, -207.9) — path anchor: north end of the sentry halls
56. **Leprous Defender** *(optional)* — entry 6223 @ (-490.5, 272.7, -211) — the way to Electrocutioner 6000: lone Leprous Defender
57. **Mechanized Sentry** *(optional)* — entry 6233 @ (-516.4, 281.1, -211.5) — the way to Electrocutioner 6000: lone Mechanized Sentry
58. **Mechanized Sentry** *(optional)* — entry 6233 @ (-539, 299.7, -213.3) — the way to Electrocutioner 6000: lone Mechanized Sentry
59. **Gnomeregan path lower ramp** *(optional)* — entry 1 @ (-532.5, 297.7, -212.1) — path anchor: top of the ramp that leads down to the lower hall
60. **Gnomeregan path Grubbis to Electrocutioner 6000 13** *(optional)* — entry 1 @ (-535.2, 309.4, -216.7) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
61. **Gnomeregan path lower ramp foot** *(optional)* — entry 1 @ (-548.9, 349.9, -230.3) — path anchor: foot of the lower ramp
62. **Mechanized Sentry** *(optional)* — entry 6233 @ (-538.5, 370.8, -231.4) — the way to Electrocutioner 6000: lone Mechanized Sentry
63. **Leprous Technician** *(optional)* — entry 6222 @ (-532, 416.3, -230.5) — the way to Electrocutioner 6000: a Leprous Assistant and a Leprous Technician
64. **Gnomeregan path lower hall west** *(optional)* — entry 1 @ (-532.4, 408, -230.6) — path anchor: lower hall west
65. **Gnomeregan path Grubbis to Electrocutioner 6000 14** *(optional)* — entry 1 @ (-505.6, 423.5, -230.5) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 62 yd of path)
66. **Leprous Assistant** *(optional)* — entry 7603 @ (-480.3, 440.9, -230.5) — the way to Electrocutioner 6000: four Leprous Assistants and a Mechanized Sentry
67. **Leprous Assistant** *(optional)* — entry 7603 @ (-464.1, 453.5, -230.5) — the way to Electrocutioner 6000: two Leprous Assistants
68. **Gnomeregan path lower hall east** *(optional)* — entry 1 @ (-471.5, 446.5, -230.6) — path anchor: lower hall east
69. **Leprous Assistant** *(optional)* — entry 7603 @ (-469.3, 480, -230.6) — the way to Electrocutioner 6000: four Leprous Assistants and a Mechanized Sentry
70. **Leprous Assistant** *(optional)* — entry 7603 @ (-467.9, 517, -230.5) — the way to Electrocutioner 6000: a Leprous Assistant and a Leprous Technician
71. **Gnomeregan path lower hall north** *(optional)* — entry 1 @ (-465.6, 512.2, -230.6) — path anchor: lower hall north
72. **Mechanized Sentry** *(optional)* — entry 6233 @ (-480, 553.2, -230.6) — the way to Electrocutioner 6000: four Leprous Assistants, a Leprous Technician and a Mechanized Sentry
73. **Gnomeregan path Grubbis to Electrocutioner 6000 15** *(optional)* — entry 1 @ (-486.4, 565.3, -230.5) — path anchor: the way from Grubbis to Electrocutioner 6000 (the straight line leaves the mesh)
74. **Leprous Technician** *(optional)* — entry 6222 @ (-515.6, 587.2, -230.6) — the way to Electrocutioner 6000: lone Leprous Technician
75. **Gnomeregan path lower hall corner** *(optional)* — entry 1 @ (-531.5, 587.7, -230.6) — path anchor: north corner of the lower hall; the ramp up to Electrocutioner 6000 starts here
76. **Gnomeregan path Grubbis to Electrocutioner 6000 16** *(optional)* — entry 1 @ (-543.4, 534, -216.6) — path anchor: the way from Grubbis to Electrocutioner 6000 (a leg of 89 yd of path and the straight line leaves the mesh)
77. **Electrocutioner 6000** — entry 6235 @ (-552, 502.9, -216.7) — drops the Workshop Key; the Workshop Door it opens is not on the way to the later bosses
78. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 1** *(optional)* — entry 1 @ (-546.8, 533.6, -216.4) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 105 yd of path and the straight line leaves the mesh)
79. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 2** *(optional)* — entry 1 @ (-536.9, 582.8, -229.3) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 105 yd of path and the straight line leaves the mesh)
80. **Leprous Assistant** *(optional)* — entry 7603 @ (-552.4, 597.7, -230.6) — the way to Crowd Pummeler 9-60: two Leprous Assistants
81. **Gnomeregan path lower hall far west** *(optional)* — entry 1 @ (-576, 588, -230) — path anchor: on the floor of the lower hall west of the ramp; the way to the next boss leaves the hall here
82. **Leprous Assistant** *(optional)* — entry 7603 @ (-599.2, 579.2, -230.6) — the way to Crowd Pummeler 9-60: two Leprous Assistants
83. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 3** *(optional)* — entry 1 @ (-628.8, 550.6, -230.5) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 79 yd of path and the straight line leaves the mesh)
84. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 4** *(optional)* — entry 1 @ (-634.4, 537.8, -230.5) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 79 yd of path and the straight line leaves the mesh)
85. **Leprous Technician** *(optional)* — entry 6222 @ (-635.6, 513.2, -230.6) — the way to Crowd Pummeler 9-60: three Leprous Assistants, a Leprous Technician and a Mechanized Sentry
86. **Gnomeregan path long hall** *(optional)* — entry 1 @ (-634, 500, -230) — path anchor: the long hall west of Electrocutioner 6000 (it runs south)
87. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 5** *(optional)* — entry 1 @ (-634.8, 439.5, -230.5) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 78 yd of path and the straight line leaves the mesh)
88. **Gnomeregan path long hall south** *(optional)* — entry 1 @ (-641, 423, -230) — path anchor: south end of the long hall
89. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 6** *(optional)* — entry 1 @ (-645.3, 417.1, -230.5) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 65 yd of path and the straight line leaves the mesh)
90. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 7** *(optional)* — entry 1 @ (-641.8, 407.2, -230.4) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 65 yd of path and the straight line leaves the mesh)
91. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 8** *(optional)* — entry 1 @ (-625, 380.8, -246.6) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 65 yd of path and the straight line leaves the mesh)
92. **Leprous Defender** *(optional)* — entry 6223 @ (-617.5, 370.7, -247.2) — the way to Crowd Pummeler 9-60: lone Leprous Defender
93. **Gnomeregan path ramp down** *(optional)* — entry 1 @ (-628, 366, -250) — path anchor: ramp down to the lowest level
94. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 9** *(optional)* — entry 1 @ (-640.9, 361.4, -255.5) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 82 yd of path and the straight line leaves the mesh)
95. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 10** *(optional)* — entry 1 @ (-660.2, 385.3, -272.1) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 82 yd of path and the straight line leaves the mesh)
96. **Leprous Assistant** *(optional)* — entry 7603 @ (-680, 412.7, -273.1) — the way to Crowd Pummeler 9-60: lone Leprous Assistant
97. **Gnomeregan path lowest level** *(optional)* — entry 1 @ (-686, 405, -273) — path anchor: bottom of the ramp
98. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 11** *(optional)* — entry 1 @ (-715.6, 436.9, -272.9) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 88 yd of path and the straight line leaves the mesh)
99. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 12** *(optional)* — entry 1 @ (-723.6, 437.6, -272.9) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 88 yd of path and the straight line leaves the mesh)
100. **Gnomeregan path workshop west** *(optional)* — entry 1 @ (-757, 418, -272) — path anchor: the passage west towards Crowd Pummeler 9-60
101. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 13** *(optional)* — entry 1 @ (-789.2, 420.1, -272.3) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 67 yd of path)
102. **Mechano-Frostwalker** *(optional)* — entry 6227 @ (-822.5, 425.8, -272.6) — the way to Crowd Pummeler 9-60: three Leprous Assistants, two Leprous Machinesmiths, a Mechanized Sentry and a Mechano-Frostwalker
103. **Gnomeregan path workshop far** *(optional)* — entry 1 @ (-848, 430, -272) — path anchor: end of the passage; Crowd Pummeler 9-60 stands 70 yd south
104. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 14** *(optional)* — entry 1 @ (-876.7, 430.7, -272.3) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 105 yd of path and the straight line leaves the mesh)
105. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 15** *(optional)* — entry 1 @ (-889.6, 422.5, -272.3) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 105 yd of path and the straight line leaves the mesh)
106. **Gnomeregan path Electrocutioner 6000 to Crowd Pummeler 9-60 16** *(optional)* — entry 1 @ (-895.6, 383.2, -272.3) — path anchor: the way from Electrocutioner 6000 to Crowd Pummeler 9-60 (a leg of 105 yd of path and the straight line leaves the mesh)
107. **Crowd Pummeler 9-60** — entry 6229 @ (-889.1, 360.7, -272.5) — dead end west of the lowest level; the way there has no door
108. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 1** *(optional)* — entry 1 @ (-895.6, 382.9, -272.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 133 yd of path and the straight line leaves the mesh)
109. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 2** *(optional)* — entry 1 @ (-889.1, 424, -272.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 133 yd of path and the straight line leaves the mesh)
110. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 3** *(optional)* — entry 1 @ (-877, 430.7, -272.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 133 yd of path and the straight line leaves the mesh)
111. **Gnomeregan path way back west** *(optional)* — entry 1 @ (-820, 431, -272) — path anchor: the way back from Crowd Pummeler 9-60 east along the passage
112. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 4** *(optional)* — entry 1 @ (-807.7, 422.8, -272.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 104 yd of path and the straight line leaves the mesh)
113. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 5** *(optional)* — entry 1 @ (-767.8, 416.2, -272.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 104 yd of path and the straight line leaves the mesh)
114. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 6** *(optional)* — entry 1 @ (-754.4, 417.9, -272.4) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 104 yd of path and the straight line leaves the mesh)
115. **Gnomeregan path way back middle** *(optional)* — entry 1 @ (-727, 442, -273) — path anchor: the passage back to the lowest level
116. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 7** *(optional)* — entry 1 @ (-705.8, 429.9, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 106 yd of path and the straight line leaves the mesh)
117. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 8** *(optional)* — entry 1 @ (-677.8, 420.5, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 106 yd of path and the straight line leaves the mesh)
118. **Leprous Technician** *(optional)* — entry 6222 @ (-633.9, 447.4, -273.1) — the way to Mekgineer Thermaplugg: two Leprous Technicians and a Leprous Assistant
119. **Gnomeregan path way back east** *(optional)* — entry 1 @ (-643, 454, -273) — path anchor: east end of the passage
120. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 9** *(optional)* — entry 1 @ (-621.2, 454.5, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 101 yd of path and the straight line leaves the mesh)
121. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 10** *(optional)* — entry 1 @ (-602.9, 469.5, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 101 yd of path and the straight line leaves the mesh)
122. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 11** *(optional)* — entry 1 @ (-610.6, 473.2, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 101 yd of path and the straight line leaves the mesh)
123. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 12** *(optional)* — entry 1 @ (-614.6, 484.3, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 101 yd of path and the straight line leaves the mesh)
124. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 13** *(optional)* — entry 1 @ (-618.8, 501.8, -272.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 101 yd of path and the straight line leaves the mesh)
125. **Gnomeregan path way back hall** *(optional)* — entry 1 @ (-628, 521, -273) — path anchor: lowest level under the long hall; the way down to Thermaplugg starts here
126. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 14** *(optional)* — entry 1 @ (-649.5, 530.4, -273.3) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (the straight line leaves the mesh)
127. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 15** *(optional)* — entry 1 @ (-660.9, 534.9, -276.8) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (the straight line leaves the mesh)
128. **Mechanized Guardian** *(optional)* — entry 6234 @ (-672.5, 539.3, -285.7) — the way to Mekgineer Thermaplugg: a Dark Iron Agent and a Mechanized Guardian
129. **Gnomeregan path way down** *(optional)* — entry 1 @ (-686, 541, -289) — path anchor: top of the spiral ramps to the final chamber
130. **Dark Iron Agent** *(optional)* — entry 6212 @ (-706.8, 549.3, -295.5) — the way to Mekgineer Thermaplugg: lone Dark Iron Agent
131. **Arcane Nullifier X-21** *(optional)* — entry 6232 @ (-735.9, 556, -303.7) — the way to Mekgineer Thermaplugg: an Arcane Nullifier X-21 and a Dark Iron Agent
132. **Dark Iron Agent** *(optional)* — entry 6212 @ (-755.6, 580.2, -303.7) — the way to Mekgineer Thermaplugg: an Arcane Nullifier X-21 and a Dark Iron Agent
133. **Gnomeregan path spiral 1** *(optional)* — entry 1 @ (-754, 580, -304) — path anchor: lower spiral ramp (first turn) (a second ramp winds above it to the Dark Iron Ambassador)
134. **Dark Iron Agent** *(optional)* — entry 6212 @ (-751, 604.8, -306) — the way to Mekgineer Thermaplugg: lone Dark Iron Agent
135. **Dark Iron Agent** *(optional)* — entry 6212 @ (-743.1, 622.6, -312.7) — the way to Mekgineer Thermaplugg: two Dark Iron Agents and a Mechanized Guardian
136. **Gnomeregan path spiral 2** *(optional)* — entry 1 @ (-741, 632, -316) — path anchor: lower spiral ramp (second turn)
137. **Arcane Nullifier X-21** *(optional)* — entry 6232 @ (-737.3, 659.8, -323.5) — the way to Mekgineer Thermaplugg: two Dark Iron Agents and an Arcane Nullifier X-21
138. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 16** *(optional)* — entry 1 @ (-730.1, 682.3, -330.6) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (the straight line leaves the mesh)
139. **Mechanized Guardian** *(optional)* — entry 6234 @ (-727.2, 693.4, -330.7) — the way to Mekgineer Thermaplugg: a Dark Iron Agent and a Mechanized Guardian
140. **Gnomeregan path spiral 3** *(optional)* — entry 1 @ (-724, 690, -331) — path anchor: foot of the spiral ramps
141. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 17** *(optional)* — entry 1 @ (-708.5, 702.8, -330.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (the straight line leaves the mesh)
142. **Dark Iron Agent** *(optional)* — entry 6212 @ (-688.2, 704.6, -330.7) — the way to Mekgineer Thermaplugg: lone Dark Iron Agent
143. **Mechanized Guardian** *(optional)* — entry 6234 @ (-664.3, 697.7, -331.7) — the way to Mekgineer Thermaplugg: a Dark Iron Agent and a Mechanized Guardian
144. **Gnomeregan path final passage** *(optional)* — entry 1 @ (-663, 695, -332) — path anchor: passage east to the door of the final chamber
145. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 18** *(optional)* — entry 1 @ (-651.9, 684.7, -326.5) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 74 yd of path and the straight line leaves the mesh)
146. **Dark Iron Agent** *(optional)* — entry 6212 @ (-705.8, 692.9, -318) — the way to Mekgineer Thermaplugg: three Dark Iron Agents
147. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 19** *(optional)* — entry 1 @ (-717.1, 687, -317.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 125 yd of path and the straight line leaves the mesh)
148. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 20** *(optional)* — entry 1 @ (-720.2, 674.6, -317.6) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 125 yd of path and the straight line leaves the mesh)
149. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 21** *(optional)* — entry 1 @ (-730.3, 635, -304.2) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 125 yd of path and the straight line leaves the mesh)
150. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 22** *(optional)* — entry 1 @ (-739.2, 599.7, -291.9) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 125 yd of path and the straight line leaves the mesh)
151. **Dark Iron Agent** *(optional)* — entry 6212 @ (-742.2, 581.6, -291) — the way to Mekgineer Thermaplugg: three Dark Iron Agents
152. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 23** *(optional)* — entry 1 @ (-736.2, 569.7, -290.8) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (the straight line leaves the mesh)
153. **Dark Iron Ambassador** *(optional)* — entry 6228 @ (-718.1, 565.2, -289.1) — rare (present in 15 percent of the runs); top of the upper spiral ramp north of the foot of the ramps; the walk is left out when he is not there
154. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 24** *(optional)* — entry 1 @ (-736, 569.5, -290.8) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
155. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 25** *(optional)* — entry 1 @ (-743.6, 582.7, -290.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
156. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 26** *(optional)* — entry 1 @ (-739.3, 599.3, -291.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
157. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 27** *(optional)* — entry 1 @ (-730.4, 634.6, -304) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
158. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 28** *(optional)* — entry 1 @ (-720.1, 675.1, -317.6) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
159. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 29** *(optional)* — entry 1 @ (-717.4, 686.6, -317.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
160. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 30** *(optional)* — entry 1 @ (-704.4, 694.4, -317.7) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
161. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 31** *(optional)* — entry 1 @ (-659.7, 683.7, -326.8) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
162. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 32** *(optional)* — entry 1 @ (-649.7, 684.7, -326.4) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 241 yd of path and the straight line leaves the mesh)
163. **Dark Iron Agent** *(optional)* — entry 6212 @ (-626.6, 695.1, -327) — the way to Mekgineer Thermaplugg: an Arcane Nullifier X-21, a Dark Iron Agent and a Mechanized Guardian
164. **The Final Chamber** **[door]** `gameobject` — entry 142207 @ (-618.608, 691.118, -327.049) — no script opens it; the leader opens it by hand before the walk goes through
165. **Leprous Machinesmith** *(optional)* — entry 6224 @ (-589.4, 686.1, -327) — the way to Mekgineer Thermaplugg: five Leprous Machinesmiths and two Mechanized Guardians
166. **Gnomeregan path Crowd Pummeler 9-60 to Mekgineer Thermaplugg 33** *(optional)* — entry 1 @ (-561, 677.3, -327) — path anchor: the way from Crowd Pummeler 9-60 to Mekgineer Thermaplugg (a leg of 61 yd of path)
167. **Mekgineer Thermaplugg** — entry 7800 @ (-531.3, 670.2, -325.2) — buttons must be pressed during fight (scripted): six Buttons around the room each stop one Gnome Face that sends Walking Bombs; the module has no button mechanism and does not press them
### Razorfen Kraul (LFD 16, map 47)

1. **Razorfen Quilguard** *(optional)* — entry 4436 @ (1997, 1606, 82) — entrance corridor: first pack at the junction with the way north (a Handler and two Quilguards)
2. **Razorfen Quilguard** *(optional)* — entry 4436 @ (2002, 1573, 82) — west corridor south: lone Quilguard
3. **Razorfen Quilguard** *(optional)* — entry 4436 @ (2005, 1556, 81) — west corridor south: lone Quilguard
4. **Razorfen Warrior** *(optional)* — entry 4435 @ (2016, 1551, 81) — west corridor south: lone Warrior
5. **Razorfen Handler** *(optional)* — entry 4530 @ (2016, 1537, 81) — west corridor south: lone Handler
6. **Razorfen Warrior** *(optional)* — entry 4435 @ (2005, 1531, 81) — west corridor south: lone Warrior
7. **Razorfen Quilguard** *(optional)* — entry 4436 @ (2030, 1539, 81) — west corridor south: two Quilguards east of the way
8. **Razorfen Handler** *(optional)* — entry 4530 @ (2012, 1518, 80) — west corridor south: a Handler and a Geomancer at the head of the ramp
9. **Razorfen Defender** *(optional)* — entry 4442 @ (2031, 1498, 73) — ramp west end: two wandering Defenders at the head of the ramp
10. **Razorfen Defender** *(optional)* — entry 4442 @ (2037, 1476, 68) — ramp west end: lone Defender
11. **Death's Head Adept** *(optional)* — entry 4516 @ (2064, 1459, 67) — ramp west end: first pack of the ramp below the west corridor
12. **Razorfen Groundshaker** *(optional)* — entry 4523 @ (2079, 1443, 67) — ramp
13. **Death's Head Adept** *(optional)* — entry 4516 @ (2100, 1437, 64) — ramp: a patrolling Rotting Agam'ar joins
14. **Razorfen Defender** *(optional)* — entry 4442 @ (2118, 1436, 64) — ramp: three Defenders
15. **Death's Head Adept** *(optional)* — entry 4516 @ (2133, 1461, 66) — ramp east end
16. **Razorfen Defender** *(optional)* — entry 4442 @ (2153, 1474, 67) — the climb: the lone Defender on the way up the ramp is its first pull; pulled back down the ramp, out of reach of the Beastmaster's pack 20 yd behind it; stand=2134/1459/66.9
17. **Razorfen Beastmaster** *(optional)* — entry 4532 @ (2155, 1494, 68) — the climb: a Beastmaster with its hyena and an Adept; two Defenders stand 15 yd on
18. **Razorfen Defender** *(optional)* — entry 4442 @ (2158, 1509, 68) — the climb: two Defenders at the top
19. **Razorfen Kraul path Aggem junction** *(optional)* — entry 1 @ (2151.5, 1524, 73) — path anchor: top of the climb; the way to Aggem Thorncurse leaves west here and the way on north to the upper rooms stays east
20. **Razorfen Defender** *(optional)* — entry 4442 @ (2152, 1525, 73) — Aggem junction: lone Defender
21. **Razorfen Defender** *(optional)* — entry 4442 @ (2137, 1506, 73) — way to Aggem: a patrolling Defender
22. **Razorfen Groundshaker** *(optional)* — entry 4523 @ (2136, 1493, 73) — way to Aggem: lone Groundshaker
23. **Razorfen Dustweaver** *(optional)* — entry 4522 @ (2122, 1486, 73) — way to Aggem: lone Dustweaver
24. **Razorfen Beast Trainer** *(optional)* — entry 4531 @ (2104, 1470, 74) — Aggem approach: first Beast Trainer
25. **Razorfen Beast Trainer** *(optional)* — entry 4531 @ (2102, 1450, 74) — Aggem approach: second Beast Trainer
26. **Aggem Thorncurse** — entry 4424 @ (2082.3, 1463.5, 73.2) — dead end west of the Aggem junction; the way back is the way in
27. **Razorfen Kraul path Aggem way back** *(optional)* — entry 1 @ (2126, 1491, 73) — path anchor: the way back from Aggem Thorncurse to the Aggem junction
28. **Razorfen Groundshaker** *(optional)* — entry 4523 @ (2152, 1539, 73) — north of the Aggem junction: lone Groundshaker
29. **Razorfen Groundshaker** *(optional)* — entry 4523 @ (2159, 1550, 72) — north of the Aggem junction: lone Groundshaker
30. **Quilguard Champion** *(optional)* — entry 4623 @ (2175, 1572, 75) — way to Overlord Ramtusk: two Champions
31. **Razorfen Totemic** *(optional)* — entry 4440 @ (2183, 1596, 80) — way to Overlord Ramtusk: lone Totemic
32. **Razorfen Earthbreaker** *(optional)* — entry 4525 @ (2190, 1608, 80) — way to Overlord Ramtusk: lone Earthbreaker at the door of his hall
33. **Death's Head Sage** *(optional)* — entry 4518 @ (2208, 1612, 82) — Ramtusk hall: two Sages beside the way in (their healing wards must be killed)
34. **Overlord Ramtusk** — entry 4420 @ (2203.1, 1640.1, 85.9) — with two Spearhides
35. **Razorfen Kraul path Jargba way 1** *(optional)* — entry 1 @ (2181, 1569, 75) — path anchor: the way from Overlord Ramtusk to Death Speaker Jargba: back down the corridor
36. **Razorfen Kraul path Jargba open area** *(optional)* — entry 1 @ (2173.5, 1536, 72) — path anchor: the open area at the foot of the corridor; the way to Death Speaker Jargba goes on south over the open floor on its east side; not along the ledge on the west edge
37. **Razorfen Defender** *(optional)* — entry 4442 @ (2170, 1523, 71) — open area: lone Defender
38. **Razorfen Defender** *(optional)* — entry 4442 @ (2182, 1526, 72) — open area: lone Defender
39. **Razorfen Kraul path east side** *(optional)* — entry 1 @ (2194, 1520, 73.2) — path anchor: the open floor east of the pillars (a path hugging the pillars is a pinch); the way south goes on over it
40. **Death's Head Acolyte** *(optional)* — entry 4515 @ (2192, 1499, 73) — east side: an Acolyte and a Defender
41. **Razorfen Defender** *(optional)* — entry 4442 @ (2179, 1496, 73) — east side: patrolling Defender
42. **Razorfen Geomancer** *(optional)* — entry 4520 @ (2184, 1481, 73) — east side: a Geomancer and a Dustweaver
43. **Razorfen Dustweaver** *(optional)* — entry 4522 @ (2163, 1460, 74) — Jargba approach: lone Dustweaver
44. **Razorfen Groundshaker** *(optional)* — entry 4523 @ (2143, 1450, 78) — Jargba approach: lone Groundshaker
45. **Razorfen Totemic** *(optional)* — entry 4440 @ (2144, 1431, 76) — Jargba approach: a Totemic and a Groundshaker
46. **Death Speaker Jargba** — entry 4428 @ (2146.4, 1411.2, 74) — with an Acolyte and a Groundshaker
47. **Razorfen Kraul path Agathelos way 1** *(optional)* — entry 1 @ (2154, 1458, 75) — path anchor: the way from Death Speaker Jargba to Agathelos the Raging: back over the Jargba approach
48. **Razorfen Kraul path Agathelos way 2** *(optional)* — entry 1 @ (2177, 1477, 72.8) — path anchor: east side of the open area
49. **Razorfen Kraul path Agathelos way 3** *(optional)* — entry 1 @ (2182, 1529.5, 72) — path anchor: open area
50. **Razorfen Kraul path Agathelos way 4** *(optional)* — entry 1 @ (2175, 1562, 73) — path anchor: the corridor north to the upper rooms
51. **Razorfen Kraul path Agathelos way 5** *(optional)* — entry 1 @ (2178, 1615, 82) — path anchor: north end of the corridor
52. **Razorfen Earthbreaker** *(optional)* — entry 4525 @ (2182, 1623, 81) — upper rooms: lone Earthbreaker
53. **Razorfen Totemic** *(optional)* — entry 4440 @ (2177, 1639, 81) — upper rooms: lone Totemic
54. **Quilguard Champion** *(optional)* — entry 4623 @ (2161, 1628, 82) — upper rooms: two Champions
55. **Quilguard Champion** *(optional)* — entry 4623 @ (2144, 1627, 82) — upper rooms: two Champions and a Beastmaster
56. **Razorfen Beastmaster** *(optional)* — entry 4532 @ (2146, 1615, 82) — upper rooms: lone Beastmaster
57. **Death's Head Sage** *(optional)* — entry 4518 @ (2133, 1614, 82) — upper rooms: two Sages (their healing wards must be killed)
58. **Quilguard Champion** *(optional)* — entry 4623 @ (2132, 1657, 82) — upper rooms: two Champions
59. **Razorfen Kraul path Agathelos way 6** *(optional)* — entry 1 @ (2124, 1683, 82) — path anchor: the way north to the Halmgar rooms
60. **Earthcaller Halmgar** *(optional)* — entry 4842 @ (2118.6, 1695.3, 80.3) — rare
61. **Razorfen Earthbreaker** *(optional)* — entry 4525 @ (2117, 1694, 81) — Halmgar room: an Earthbreaker (Halmgar the rare stands here too)
62. **Razorfen Earthbreaker** *(optional)* — entry 4525 @ (2123, 1708, 80) — Halmgar room: an Earthbreaker with a Sage
63. **Razorfen Stalker** *(optional)* — entry 6035 @ (2134, 1699, 81) — Halmgar room: lone Stalker
64. **Razorfen Kraul path Agathelos way 7** *(optional)* — entry 1 @ (2110, 1719, 79) — path anchor: the way north to the Champion rooms
65. **Quilguard Champion** *(optional)* — entry 4623 @ (2092, 1747, 78) — Champion rooms: two Champions
66. **Quilguard Champion** *(optional)* — entry 4623 @ (2094, 1774, 78) — Champion rooms: two patrolling Champions
67. **Razorfen Kraul path Agathelos way 8** *(optional)* — entry 1 @ (2102, 1806, 75) — path anchor: the way north
68. **Quilguard Champion** *(optional)* — entry 4623 @ (2106, 1822, 80) — Champion rooms: two Champions
69. **Razorfen Kraul path Agathelos way 9** *(optional)* — entry 1 @ (2113, 1854, 74) — path anchor: the way north
70. **Quilguard Champion** *(optional)* — entry 4623 @ (2117, 1884, 72) — Champion rooms: two Champions
71. **Razorfen Kraul path Agathelos way 10** *(optional)* — entry 1 @ (2099, 1909, 70) — path anchor: the way to the bat caves
72. **Kraul Bat** *(optional)* — entry 4538 @ (2056, 1920, 69) — bat caves: lone Bat
73. **Kraul Bat** *(optional)* — entry 4538 @ (2082, 1940, 66) — bat caves: a Bat and a Greater Bat
74. **Kraul Bat** *(optional)* — entry 4538 @ (2063, 1939, 65) — bat caves: lone Bat
75. **Kraul Bat** *(optional)* — entry 4538 @ (2078, 1962, 63) — bat caves: lone Bat
76. **Greater Kraul Bat** *(optional)* — entry 4539 @ (2077, 1981, 63) — bat caves: lone Greater Bat
77. **Ward Guardian** *(optional)* — entry 4427 @ (2067, 1999, 65) — Agathelos hall: a Ward Guardian with a Seer and a Ward Keeper
78. **Ward Guardian** *(optional)* — entry 4427 @ (2077, 2009, 62) — Agathelos hall: a Ward Guardian with a Ward Keeper
79. **Death's Head Ward Keeper** *(optional)* — entry 4625 @ (2069.2, 2015.3, 64) — channels the ward on the way to Agathelos and attacks nobody by itself; the ward opens when both keepers are dead
80. **Death's Head Ward Keeper** *(optional)* — entry 4625 @ (2063.8, 2008.8, 64.2) — the second keeper of the ward
81. **Razorfen Kraul path Agathelos way 11** *(optional)* — entry 1 @ (2039, 2011, 61) — path anchor: the narrow way west to Agathelos the Raging
82. **Agathelos the Raging** — entry 4422 @ (1994.4, 1976.4, 63.3) — roams; the party fights him where the Ward Guardians were pulled
83. **Razorfen Kraul path Charlga way 1** *(optional)* — entry 1 @ (2039, 2011, 61) — path anchor: the way back east from Agathelos the Raging
84. **Razorfen Kraul path Charlga way 2** *(optional)* — entry 1 @ (2073.5, 1990, 63.4) — path anchor: Agathelos hall
85. **Kraul Bat** *(optional)* — entry 4538 @ (2092, 1967, 65) — way to Charlga Razorflank: lone Bat
86. **Greater Kraul Bat** *(optional)* — entry 4539 @ (2104, 1984, 65) — way to Charlga Razorflank: a Greater Bat and a Bat
87. **Kraul Bat** *(optional)* — entry 4538 @ (2136, 1978, 60) — way to Charlga Razorflank: lone Bat
88. **Kraul Bat** *(optional)* — entry 4538 @ (2128, 2000, 64) — way to Charlga Razorflank: a Bat and a Greater Bat
89. **Kraul Bat** *(optional)* — entry 4538 @ (2152, 1988, 60) — way to Charlga Razorflank: a Bat and a Greater Bat
90. **Kraul Bat** *(optional)* — entry 4538 @ (2162, 1961, 59) — way to Charlga Razorflank: three Bats
91. **Razorfen Kraul path Charlga way 3** *(optional)* — entry 1 @ (2161.5, 1963.5, 59.2) — path anchor: the bat caves lead on east to the Blind Hunter and north to Charlga Razorflank
92. **Kraul Bat** *(optional)* — entry 4538 @ (2189, 1975, 56) — way to the Blind Hunter: lone Bat
93. **Blind Hunter** *(optional)* — entry 4425 @ (2200.8, 1978.2, 56.7) — rare
94. **Razorfen Kraul path Charlga way 4** *(optional)* — entry 1 @ (2168.5, 1957.5, 58.4) — path anchor: the way back from the Blind Hunter to the way north
95. **Razorfen Kraul path Charlga way 5** *(optional)* — entry 1 @ (2156.5, 1930.5, 66.4) — path anchor: foot of the ramp north to Charlga Razorflank
96. **Quilguard Champion** *(optional)* — entry 4623 @ (2157, 1934, 66) — way to Charlga Razorflank: a Champion with two Stalkers and a Totemic
97. **Razorfen Stalker** *(optional)* — entry 6035 @ (2162, 1920, 67) — way to Charlga Razorflank: lone Stalker
98. **Death's Head Sage** *(optional)* — entry 4518 @ (2142, 1919, 67) — way to Charlga Razorflank: lone Sage
99. **Razorfen Kraul path Charlga way 6** *(optional)* — entry 1 @ (2167.5, 1916, 70) — path anchor: the ramp north
100. **Razorfen Kraul path Charlga way 7** *(optional)* — entry 1 @ (2184.5, 1911.5, 70.7) — path anchor: the ramp north
101. **Razorfen Kraul path Charlga way 8** *(optional)* — entry 1 @ (2196.5, 1889.5, 72.4) — path anchor: approach to the hall of Charlga Razorflank
102. **Charlga Razorflank** — entry 4421 @ (2190.4, 1864.3, 79.1)
### Scarlet Monastery - Graveyard (LFD 18, map 189)

1. [Graveyard] **Interrogator Vishas** — entry 3983 @ (1786.6, 1124.4, 7.6)
2. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 1** *(optional)* — entry 1 @ (1788.4, 1124.9, 7.9) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (the straight line leaves the mesh)
3. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 2** *(optional)* — entry 1 @ (1785.8, 1137.4, 8.1) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (the straight line leaves the mesh)
4. [Graveyard] **Scarlet Torturer** *(optional)* — entry 4306 @ (1793.1, 1146.4, 7.6) — the way to Bloodmage Thalnos: two Scarlet Torturers, a Scarlet Scryer and a Suffering Victim
5. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 3** *(optional)* — entry 1 @ (1784.6, 1149.8, 7.9) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
6. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 4** *(optional)* — entry 1 @ (1784, 1164.1, 6.9) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
7. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 5** *(optional)* — entry 1 @ (1798, 1172.2, 7) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
8. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 6** *(optional)* — entry 1 @ (1797.7, 1195.5, 17.3) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
9. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 7** *(optional)* — entry 1 @ (1796.9, 1216.4, 18.5) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
10. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 8** *(optional)* — entry 1 @ (1772.4, 1247.3, 17.7) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 144 yd of path and the straight line leaves the mesh)
11. [Graveyard] **Ironspine** *(optional)* — entry 6489 @ (1749.6, 1247.4, 18.2) — rare, Forlorn Cloister
12. [Graveyard] **Unfettered Spirit** *(optional)* — entry 4308 @ (1760.1, 1281.2, 18.2) — the way to Bloodmage Thalnos: three Unfettered Spirits
13. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 9** *(optional)* — entry 1 @ (1773, 1281.1, 17.9) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (the straight line leaves the mesh)
14. [Graveyard] **Unfettered Spirit** *(optional)* — entry 4308 @ (1773.1, 1307.3, 17.6) — the way to Bloodmage Thalnos: two Unfettered Spirits
15. [Graveyard] **Anguished Dead** *(optional)* — entry 6426 @ (1787.2, 1334.6, 19) — the way to Bloodmage Thalnos: lone Anguished Dead
16. [Graveyard] **Anguished Dead** *(optional)* — entry 6426 @ (1795.4, 1362.8, 19) — the way to Bloodmage Thalnos: lone Anguished Dead
17. [Graveyard] **Anguished Dead** *(optional)* — entry 6426 @ (1817.8, 1400.2, 21.3) — the way to Bloodmage Thalnos: lone Anguished Dead
18. [Graveyard] **Azshir the Sleepless** *(optional)* — entry 6490 @ (1851, 1392.8, 20.5) — rare
19. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 10** *(optional)* — entry 1 @ (1818.3, 1391, 20.3) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 95 yd of path and the straight line leaves the mesh)
20. [Graveyard] **path Interrogator Vishas to Bloodmage Thalnos 11** *(optional)* — entry 1 @ (1794.9, 1370.2, 18.9) — path anchor: the way from Interrogator Vishas to Bloodmage Thalnos (a leg of 95 yd of path and the straight line leaves the mesh)
21. [Graveyard] **Anguished Dead** *(optional)* — entry 6426 @ (1770.3, 1358.3, 18.5) — the way to Bloodmage Thalnos: lone Anguished Dead
22. [Graveyard] **Fallen Champion** *(optional)* — entry 6488 @ (1756.2, 1345.4, 19.4) — rare
23. [Graveyard] **Bloodmage Thalnos** — entry 4543 @ (1820.3, 1416.7, -7.9)
### Scarlet Monastery - Library (LFD 165, map 189)

1. [Library] **Houndmaster Loksey** — entry 3974 @ (119.9, -260.9, 18.6)
2. [Library] **Arcanist Doan** — entry 6487 @ (148.3, -428.7, 18.5) — drops Scarlet Key
### Scarlet Monastery - Armory (LFD 163, map 189)

1. [Armory] **Herod** — entry 3975 @ (1965.1, -431.6, 6.3) — Scarlet Key door
### Scarlet Monastery - Cathedral (LFD 164, map 189)

1. [Cathedral] **Scarlet Centurion** *(optional)* — entry 4301 @ (1061.5, 1386, 30) — nave entrance: south pair
2. [Cathedral] **Scarlet Centurion** *(optional)* — entry 4301 @ (1061.5, 1410.5, 30) — nave entrance: north pair
3. [Cathedral] **Scarlet Chaplain** *(optional)* — entry 4299 @ (1078.9, 1377.9, 30.4) — nave west: south group with two chaplains and a centurion
4. [Cathedral] **Scarlet Chaplain** *(optional)* — entry 4299 @ (1079.3, 1417.2, 30.4) — nave west: north group with a chaplain and a centurion (a wizard patrols)
5. [Cathedral] **Scarlet Abbot** *(optional)* — entry 4303 @ (1093.9, 1405.2, 30.4) — nave west: abbot and monk north of the centre
6. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1087, 1392, 30) — nave west: central group
7. [Cathedral] **Scarlet Centurion** *(optional)* — entry 4301 @ (1100, 1422, 30) — nave: north lane
8. [Cathedral] **Scarlet Abbot** *(optional)* — entry 4303 @ (1107, 1403.8, 30.4) — nave centre: two abbots
9. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1103, 1380, 30) — nave: south lane
10. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1119, 1403.4, 30.4) — nave centre east: abbot and monk with a champion
11. [Cathedral] **Scarlet Wizard** *(optional)* — entry 4300 @ (1123.1, 1377.7, 30.4) — nave south east: wizard and centurion
12. [Cathedral] **Scarlet Monk** *(optional)* — entry 4540 @ (1131.2, 1390.6, 30.4) — nave east: monk and champion (a monk row; a champion row can fall back to the side champion south of Mograine)
13. [Cathedral] **Scarlet Abbot** *(optional)* — entry 4303 @ (1131.2, 1405.1, 30.4) — nave east: abbot and monk north of the centre
14. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1124, 1415, 30) — nave east: north lane
15. [Cathedral] **Path nave to south side 1** *(optional)* — entry 1 @ (1128, 1375, 31.3) — path anchor on the south lane beside the platform; 35 yd from Mograine
16. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1138.5, 1369.4, 30.4) — south side: the champion that patrols beside the platform; alone and 33 yd from Mograine
17. [Cathedral] **Scarlet Wizard** *(optional)* — entry 4300 @ (1137.7, 1341.9, 30.4) — south side: wizard and centurion with a champion; Mograine otherwise calls them into his fight
18. [Cathedral] **Scarlet Monk** *(optional)* — entry 4540 @ (1166.9, 1340.4, 31.6) — south side east end: a single monk; Fairbanks room is behind the secret door
19. [Cathedral] **Path south side to nave 1** *(optional)* — entry 1 @ (1110, 1395, 31) — path anchor back to the nave; the direct way north passes the platform 14 yd from Mograine
20. [Cathedral] **Path nave to north room 1** *(optional)* — entry 1 @ (1128, 1424, 31.2) — path anchor on the north lane; a direct way from the east half of the nave to the north room passes 24 to 26 yd from Mograine and the way through this anchor at least 31 yd (offline navmesh check)
21. [Cathedral] **Scarlet Wizard** *(optional)* — entry 4300 @ (1136.4, 1451.2, 30.4) — north room west: two wizards (one patrols) a chaplain and a centurion; Mograine pulls them otherwise
22. [Cathedral] **Scarlet Champion** *(optional)* — entry 4302 @ (1160.3, 1438.3, 30.4) — north room east: champion and two monks; Mograine pulls them otherwise
23. [Cathedral] **Scarlet Chaplain** *(optional)* — entry 4299 @ (1159.6, 1456.7, 30.4) — north room east: chaplain and monk at the far wall; Mograine pulls them otherwise
24. [Cathedral] **Scarlet Commander Mograine** — entry 3976 @ (1153.9, 1398.4, 32.6) — clear the nave and the south side and the north room first; encounter=-
25. [Cathedral] **High Inquisitor Whitemane** **[event]** — entry 3977 @ (1202.1, 1399.1, 29.1) — enters + resurrects Mograine (scripted)
26. [Cathedral] **High Inquisitor Fairbanks** *(optional)* — entry 4542 @ (1158.9, 1354.3, 30.4) — hidden room; after the bosses so that the walk to it does not pull Mograine
### Razorfen Downs (LFD 20, map 129)

1. **Tuten'kash** **[event]** `unknown` — gong summons (script)
2. **Mordresh Fire Eye** — entry 7357 @ (2466.6, 671.4, 63.5) — Bone Pile
3. **Splinterbone Skeleton** *(optional)* — entry 7343 @ (2485.1, 686.1, 54) — the way to Glutton: three Splinterbone Skeletons
4. **Razorfen Downs path Mordresh Fire Eye to Glutton 1** *(optional)* — entry 1 @ (2505.9, 696.6, 51.4) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 123 yd of path and the straight line leaves the mesh)
5. **Razorfen Downs path Mordresh Fire Eye to Glutton 2** *(optional)* — entry 1 @ (2520.4, 737.1, 40.6) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 123 yd of path and the straight line leaves the mesh)
6. **Razorfen Downs path Mordresh Fire Eye to Glutton 3** *(optional)* — entry 1 @ (2515.6, 748.7, 40.3) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 123 yd of path and the straight line leaves the mesh)
7. **Razorfen Downs path Mordresh Fire Eye to Glutton 4** *(optional)* — entry 1 @ (2507.4, 751.9, 40.1) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 123 yd of path and the straight line leaves the mesh)
8. **Razorfen Downs path Mordresh Fire Eye to Glutton 5** *(optional)* — entry 1 @ (2482.7, 749.5, 46.4) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 123 yd of path and the straight line leaves the mesh)
9. **Withered Quilguard** *(optional)* — entry 7329 @ (2486.6, 764, 46.2) — the way to Glutton: lone Withered Quilguard
10. **Death's Head Necromancer** *(optional)* — entry 7337 @ (2474.6, 763.8, 46.1) — the way to Glutton: a Death's Head Necromancer, a Withered Quilguard and a Withered Reaver
11. **Razorfen Downs path Mordresh Fire Eye to Glutton 6** *(optional)* — entry 1 @ (2454.4, 779.3, 44.3) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 139 yd of path and the straight line leaves the mesh)
12. **Razorfen Downs path Mordresh Fire Eye to Glutton 7** *(optional)* — entry 1 @ (2447.4, 791.1, 43.4) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 139 yd of path and the straight line leaves the mesh)
13. **Razorfen Downs path Mordresh Fire Eye to Glutton 8** *(optional)* — entry 1 @ (2445.1, 802.7, 43.6) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 139 yd of path and the straight line leaves the mesh)
14. **Razorfen Downs path Mordresh Fire Eye to Glutton 9** *(optional)* — entry 1 @ (2447.3, 838, 42.6) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 139 yd of path and the straight line leaves the mesh)
15. **Frozen Soul** *(optional)* — entry 7352 @ (2462.9, 886.7, 29.4) — the way to Glutton: two Frozen Souls, a Skeletal Frostweaver and a Thorn Eater Ghoul
16. **Frozen Soul** *(optional)* — entry 7352 @ (2470.1, 913.7, 26.6) — the way to Glutton: two Splinterbone Warriors, a Frozen Soul and a Thorn Eater Ghoul
17. **Razorfen Downs path Mordresh Fire Eye to Glutton 10** *(optional)* — entry 1 @ (2471.7, 950.1, 24.7) — path anchor: the way from Mordresh Fire Eye to Glutton (a leg of 74 yd of path)
18. **Splinterbone Warrior** *(optional)* — entry 7344 @ (2472.7, 986.8, 23.7) — the way to Glutton: a Frozen Soul, a Splinterbone Warrior and a Thorn Eater Ghoul
19. **Glutton** — entry 8567 @ (2468.7, 1006.8, 23.8)
20. **Razorfen Downs path Glutton to Amnennar the Coldbringer 1** *(optional)* — entry 1 @ (2471.9, 954.7, 24.6) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 100 yd of path and the straight line leaves the mesh)
21. **Razorfen Downs path Glutton to Amnennar the Coldbringer 2** *(optional)* — entry 1 @ (2467.5, 939.4, 24.6) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 100 yd of path and the straight line leaves the mesh)
22. **Razorfen Downs path Glutton to Amnennar the Coldbringer 3** *(optional)* — entry 1 @ (2458, 929, 30) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 100 yd of path and the straight line leaves the mesh)
23. **Frozen Soul** *(optional)* — entry 7352 @ (2446.1, 938.2, 35.1) — the way to Amnennar the Coldbringer: a Frozen Soul and a Splinterbone Warrior
24. **Razorfen Downs path Glutton to Amnennar the Coldbringer 4** *(optional)* — entry 1 @ (2410.6, 911.4, 33.4) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 78 yd of path and the straight line leaves the mesh)
25. **Splinterbone Skeleton** *(optional)* — entry 7343 @ (2378.5, 908.4, 28.8) — the way to Amnennar the Coldbringer: two Splinterbone Skeletons, a Frozen Soul, a Splinterbone Warrior and a Thorn Eater Ghoul
26. **Ragglesnout** *(optional)* — entry 7354 @ (2364.8, 904.5, 28.8) — rare, 3 spots
27. **Razorfen Downs path Glutton to Amnennar the Coldbringer 5** *(optional)* — entry 1 @ (2409.1, 910.9, 33.2) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 124 yd of path and the straight line leaves the mesh)
28. **Razorfen Downs path Glutton to Amnennar the Coldbringer 6** *(optional)* — entry 1 @ (2421.8, 916.4, 33.8) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 124 yd of path and the straight line leaves the mesh)
29. **Razorfen Downs path Glutton to Amnennar the Coldbringer 7** *(optional)* — entry 1 @ (2434.5, 938.7, 36.4) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 124 yd of path and the straight line leaves the mesh)
30. **Splinterbone Centurion** *(optional)* — entry 7346 @ (2449, 974.8, 36.2) — the way to Amnennar the Coldbringer: lone Splinterbone Centurion
31. **Razorfen Downs path Glutton to Amnennar the Coldbringer 8** *(optional)* — entry 1 @ (2449.9, 989.5, 37.1) — path anchor: the way from Glutton to Amnennar the Coldbringer (the straight line leaves the mesh)
32. **Razorfen Downs path Glutton to Amnennar the Coldbringer 9** *(optional)* — entry 1 @ (2445.7, 1001.6, 39) — path anchor: the way from Glutton to Amnennar the Coldbringer (the straight line leaves the mesh)
33. **Boneflayer Ghoul** *(optional)* — entry 7347 @ (2433.6, 1013.4, 37.4) — the way to Amnennar the Coldbringer: two Boneflayer Ghouls and two Splinterbone Centurions
34. **Skeletal Summoner** *(optional)* — entry 7342 @ (2410.8, 1016.9, 37.2) — the way to Amnennar the Coldbringer: two Splinterbone Centurions, a Skeletal Summoner and a Splinterbone Warrior
35. **Boneflayer Ghoul** *(optional)* — entry 7347 @ (2398.3, 1017.3, 37.5) — the way to Amnennar the Coldbringer: lone Boneflayer Ghoul
36. **Razorfen Downs path Glutton to Amnennar the Coldbringer 10** *(optional)* — entry 1 @ (2368.3, 1006.4, 38.3) — path anchor: the way from Glutton to Amnennar the Coldbringer (the straight line leaves the mesh)
37. **Boneflayer Ghoul** *(optional)* — entry 7347 @ (2357.9, 987.1, 39) — the way to Amnennar the Coldbringer: a Boneflayer Ghoul, a Skeletal Summoner and a Splinterbone Centurion
38. **Splinterbone Centurion** *(optional)* — entry 7346 @ (2349.9, 971.2, 41.1) — the way to Amnennar the Coldbringer: lone Splinterbone Centurion
39. **Boneflayer Ghoul** *(optional)* — entry 7347 @ (2363.8, 950.5, 41.4) — the way to Amnennar the Coldbringer: two Boneflayer Ghouls and two Splinterbone Centurions
40. **Razorfen Downs path Glutton to Amnennar the Coldbringer 11** *(optional)* — entry 1 @ (2368.6, 938.7, 42.4) — path anchor: the way from Glutton to Amnennar the Coldbringer (the straight line leaves the mesh)
41. **Splinterbone Centurion** *(optional)* — entry 7346 @ (2399.1, 934.3, 43.2) — the way to Amnennar the Coldbringer: three Splinterbone Centurions
42. **Razorfen Downs path Glutton to Amnennar the Coldbringer 12** *(optional)* — entry 1 @ (2403.2, 937.6, 44.9) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 72 yd of path and the straight line leaves the mesh)
43. **Razorfen Downs path Glutton to Amnennar the Coldbringer 13** *(optional)* — entry 1 @ (2412.5, 931.3, 44.1) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 72 yd of path and the straight line leaves the mesh)
44. **Razorfen Downs path Glutton to Amnennar the Coldbringer 14** *(optional)* — entry 1 @ (2424.9, 950.2, 45.9) — path anchor: the way from Glutton to Amnennar the Coldbringer (a leg of 72 yd of path and the straight line leaves the mesh)
45. **Splinterbone Centurion** *(optional)* — entry 7346 @ (2424.1, 985.8, 48.9) — the way to Amnennar the Coldbringer: two Splinterbone Centurions, a Boneflayer Ghoul and a Skeletal Summoner
46. **Razorfen Downs path Glutton to Amnennar the Coldbringer 15** *(optional)* — entry 1 @ (2424.2, 992.4, 49.6) — path anchor: the way from Glutton to Amnennar the Coldbringer (the straight line leaves the mesh)
47. **Splinterbone Centurion** *(optional)* — entry 7346 @ (2385, 989.4, 54.1) — the way to Amnennar the Coldbringer: three Splinterbone Centurions
48. **Amnennar the Coldbringer** — entry 7358 @ (2403.4, 960.9, 55.1)
49. **Plaguemaw the Rotting** *(optional)* `script` — entry 7356 (no static spawn) — quest event
### Uldaman (LFD 22, map 70)

1. **Baelog** — entry 6906 @ (-353, 117.2, -44.4) — with Eric "The Swift" + Olaf
2. **Uldaman path Baelog to Revelosh 1** *(optional)* — entry 1 @ (-341.5, 117.2, -53.7) — path anchor: the way from Baelog to Revelosh (the straight line leaves the mesh)
3. **Stonevault Oracle** *(optional)* — entry 4852 @ (-331.7, 119, -53.4) — the way to Revelosh: a Stonevault Cave Lurker and a Stonevault Oracle
4. **Stonevault Cave Lurker** *(optional)* — entry 4850 @ (-317.7, 117.7, -49) — the way to Revelosh: lone Stonevault Cave Lurker
5. **Stonevault Cave Lurker** *(optional)* — entry 4850 @ (-305, 131.6, -46.5) — the way to Revelosh: lone Stonevault Cave Lurker
6. **Stonevault Oracle** *(optional)* — entry 4852 @ (-296.9, 140.8, -46.6) — the way to Revelosh: lone Stonevault Oracle
7. **Stonevault Rockchewer** *(optional)* — entry 4851 @ (-276.4, 136.5, -47.3) — the way to Revelosh: lone Stonevault Rockchewer
8. **Stonevault Rockchewer** *(optional)* — entry 4851 @ (-276, 169.2, -47.3) — the way to Revelosh: two Stonevault Rockchewers and a Stonevault Oracle
9. **Stonevault Oracle** *(optional)* — entry 4852 @ (-233.5, 170.9, -44.6) — the way to Revelosh: lone Stonevault Oracle
10. **Revelosh** — entry 6910 @ (-225.6, 161.2, -44.5)
11. **Stonevault Cave Lurker** *(optional)* — entry 4850 @ (-232, 198.1, -44.5) — the way to Ancient Stone Keeper: two Stonevault Cave Lurkers
12. **Stonevault Ambusher** *(optional)* — entry 7175 @ (-221.4, 214.3, -49.4) — the way to Ancient Stone Keeper: lone Stonevault Ambusher
13. **Stonevault Ambusher** *(optional)* — entry 7175 @ (-235.3, 214.8, -49.4) — the way to Ancient Stone Keeper: three Stonevault Ambushers
14. **Stonevault Cave Lurker** *(optional)* — entry 4850 @ (-242.1, 241.3, -48) — the way to Ancient Stone Keeper: lone Stonevault Cave Lurker
15. **Stonevault Cave Lurker** *(optional)* — entry 4850 @ (-230.4, 255.1, -49.5) — the way to Ancient Stone Keeper: lone Stonevault Cave Lurker
16. **Stonevault Oracle** *(optional)* — entry 4852 @ (-244.2, 266.8, -50.3) — the way to Ancient Stone Keeper: lone Stonevault Oracle
17. **Ironaya** *(optional)* — entry 7228 @ (-235.7, 309.6, -47.6) — door needs Staff of Prehistoria
18. **Uldaman path Revelosh to Ancient Stone Keeper 1** *(optional)* — entry 1 @ (-225.8, 263.4, -49.9) — path anchor: the way from Revelosh to Ancient Stone Keeper (a leg of 118 yd of path and the straight line leaves the mesh)
19. **Uldaman path Revelosh to Ancient Stone Keeper 2** *(optional)* — entry 1 @ (-218.8, 258.3, -49.2) — path anchor: the way from Revelosh to Ancient Stone Keeper (a leg of 118 yd of path and the straight line leaves the mesh)
20. **Uldaman path Revelosh to Ancient Stone Keeper 3** *(optional)* — entry 1 @ (-197.6, 266.6, -48.8) — path anchor: the way from Revelosh to Ancient Stone Keeper (a leg of 118 yd of path and the straight line leaves the mesh)
21. **Uldaman path Revelosh to Ancient Stone Keeper 4** *(optional)* — entry 1 @ (-184.8, 294.7, -49.4) — path anchor: the way from Revelosh to Ancient Stone Keeper (a leg of 118 yd of path and the straight line leaves the mesh)
22. **Uldaman path Revelosh to Ancient Stone Keeper 5** *(optional)* — entry 1 @ (-177.7, 297.7, -52.2) — path anchor: the way from Revelosh to Ancient Stone Keeper (a leg of 118 yd of path and the straight line leaves the mesh)
23. **Cleft Scorpid** *(optional)* — entry 7078 @ (-174.7, 292.8, -53.6) — the way to Ancient Stone Keeper: four Cleft Scorpids
24. **Jadespine Basilisk** *(optional)* — entry 4863 @ (-179, 321.7, -52.7) — the way to Ancient Stone Keeper: lone Jadespine Basilisk
25. **Venomlash Scorpid** *(optional)* — entry 7022 @ (-156, 319.1, -49.1) — the way to Ancient Stone Keeper: lone Venomlash Scorpid
26. **Jadespine Basilisk** *(optional)* — entry 4863 @ (-141, 312.5, -44.4) — the way to Ancient Stone Keeper: lone Jadespine Basilisk
27. **Uldaman path Revelosh to Ancient Stone Keeper 6** *(optional)* — entry 1 @ (-130, 319.1, -43.9) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
28. **Earthen Rocksmasher** *(optional)* — entry 7011 @ (-108.9, 315.1, -48) — the way to Ancient Stone Keeper: three Earthen Rocksmashers and an Earthen Sculptor
29. **Uldaman path Revelosh to Ancient Stone Keeper 7** *(optional)* — entry 1 @ (-105.2, 318.7, -48.6) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
30. **Uldaman path Revelosh to Ancient Stone Keeper 8** *(optional)* — entry 1 @ (-97, 314.7, -50.1) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
31. **Uldaman path Revelosh to Ancient Stone Keeper 9** *(optional)* — entry 1 @ (-91.8, 305.9, -50.7) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
32. **Uldaman path Revelosh to Ancient Stone Keeper 10** *(optional)* — entry 1 @ (-88.5, 295.1, -47.4) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
33. **Earthen Rocksmasher** *(optional)* — entry 7011 @ (-91.3, 281.9, -47.5) — the way to Ancient Stone Keeper: three Earthen Rocksmashers
34. **Earthen Sculptor** *(optional)* — entry 7012 @ (-88.3, 262.8, -47.6) — the way to Ancient Stone Keeper: two Earthen Sculptors and an Earthen Rocksmasher
35. **Uldaman path Revelosh to Ancient Stone Keeper 11** *(optional)* — entry 1 @ (-89.1, 241.7, -49.7) — path anchor: the way from Revelosh to Ancient Stone Keeper (the straight line leaves the mesh)
36. **Earthen Sculptor** *(optional)* — entry 7012 @ (-80.2, 237.2, -49.6) — the way to Ancient Stone Keeper: two Earthen Rocksmashers and two Earthen Sculptors
37. **Earthen Rocksmasher** *(optional)* — entry 7011 @ (-43.6, 237.3, -48.3) — the way to Ancient Stone Keeper: lone Earthen Rocksmasher
38. **Ancient Stone Keeper** — entry 7206 @ (-38.4, 221.3, -48.4)
39. **Earthen Sculptor** *(optional)* — entry 7012 @ (-42.3, 263.9, -48.9) — the way to Galgann Firehammer: lone Earthen Sculptor
40. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 1** *(optional)* — entry 1 @ (-39, 272.1, -48.3) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (the straight line leaves the mesh)
41. **Earthen Sculptor** *(optional)* — entry 7012 @ (-23.8, 278.4, -47.7) — the way to Galgann Firehammer: an Earthen Rocksmasher and an Earthen Sculptor
42. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 2** *(optional)* — entry 1 @ (-14.9, 283.2, -47.2) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (the straight line leaves the mesh)
43. **Earthen Rocksmasher** *(optional)* — entry 7011 @ (-14.8, 289.6, -46.7) — the way to Galgann Firehammer: two Earthen Rocksmashers
44. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 3** *(optional)* — entry 1 @ (-31.3, 308, -44.3) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (a leg of 66 yd of path and the straight line leaves the mesh)
45. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 4** *(optional)* — entry 1 @ (-30.8, 317.4, -41.3) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (a leg of 66 yd of path and the straight line leaves the mesh)
46. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 5** *(optional)* — entry 1 @ (-6.4, 323.3, -39.4) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (a leg of 66 yd of path and the straight line leaves the mesh)
47. **Deadly Cleft Scorpid** *(optional)* — entry 7405 @ (-17.7, 328, -46.7) — the way to Galgann Firehammer: four Deadly Cleft Scorpids
48. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 6** *(optional)* — entry 1 @ (-11, 346.1, -40.5) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (a leg of 62 yd of path and the straight line leaves the mesh)
49. **Shadowforge Sharpshooter** *(optional)* — entry 7290 @ (3.4, 383.6, -42.8) — the way to Galgann Firehammer: two Shadowforge Sharpshooters
50. **Uldaman path Ancient Stone Keeper to Galgann Firehammer 7** *(optional)* — entry 1 @ (3.3, 399, -45.5) — path anchor: the way from Ancient Stone Keeper to Galgann Firehammer (the straight line leaves the mesh)
51. **Galgann Firehammer** — entry 7291 @ (-10.4, 414.7, -46.9)
52. **Uldaman path Galgann Firehammer to Grimlok 1** *(optional)* — entry 1 @ (3.1, 399.1, -45.5) — path anchor: the way from Galgann Firehammer to Grimlok (a leg of 88 yd of path and the straight line leaves the mesh)
53. **Uldaman path Galgann Firehammer to Grimlok 2** *(optional)* — entry 1 @ (-0.7, 371.5, -43.3) — path anchor: the way from Galgann Firehammer to Grimlok (a leg of 88 yd of path and the straight line leaves the mesh)
54. **Uldaman path Galgann Firehammer to Grimlok 3** *(optional)* — entry 1 @ (2.9, 368, -42.7) — path anchor: the way from Galgann Firehammer to Grimlok (a leg of 88 yd of path and the straight line leaves the mesh)
55. **Uldaman path Galgann Firehammer to Grimlok 4** *(optional)* — entry 1 @ (15.9, 363.2, -42.1) — path anchor: the way from Galgann Firehammer to Grimlok (a leg of 88 yd of path and the straight line leaves the mesh)
56. **Stonevault Brawler** *(optional)* — entry 4855 @ (36.2, 376, -38.9) — the way to Grimlok: a Stonevault Brawler and a Stonevault Geomancer
57. **Stonevault Brawler** *(optional)* — entry 4855 @ (40.6, 359.9, -43.3) — the way to Grimlok: lone Stonevault Brawler
58. **Stonevault Geomancer** *(optional)* — entry 4853 @ (62.5, 377.9, -38.3) — the way to Grimlok: two Stonevault Brawlers and a Stonevault Geomancer
59. **Uldaman path Galgann Firehammer to Grimlok 5** *(optional)* — entry 1 @ (61, 407, -37.5) — path anchor: the way from Galgann Firehammer to Grimlok (the straight line leaves the mesh)
60. **Stonevault Brawler** *(optional)* — entry 4855 @ (55.8, 416.1, -41) — the way to Grimlok: two Stonevault Brawlers and a Stonevault Geomancer
61. **Stonevault Geomancer** *(optional)* — entry 4853 @ (37.6, 438.8, -41) — the way to Grimlok: a Stonevault Brawler and a Stonevault Geomancer
62. **Grimlok** — entry 4854 @ (56.7, 455.3, -41)
63. **Uldaman path Grimlok to Archaedas 1** *(optional)* — entry 1 @ (44.5, 429.9, -40.9) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
64. **Uldaman path Grimlok to Archaedas 2** *(optional)* — entry 1 @ (63.2, 404.6, -38.1) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
65. **Uldaman path Grimlok to Archaedas 3** *(optional)* — entry 1 @ (60.1, 400.8, -37.7) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
66. **Uldaman path Grimlok to Archaedas 4** *(optional)* — entry 1 @ (64.2, 391.4, -38.2) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
67. **Uldaman path Grimlok to Archaedas 5** *(optional)* — entry 1 @ (63.6, 385.4, -38.2) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
68. **Uldaman path Grimlok to Archaedas 6** *(optional)* — entry 1 @ (47.5, 361.1, -43.2) — path anchor: the way from Grimlok to Archaedas (a leg of 127 yd of path and the straight line leaves the mesh)
69. **Stonevault Geomancer** *(optional)* — entry 4853 @ (48.9, 340.7, -40.9) — the way to Archaedas: lone Stonevault Geomancer
70. **Stonevault Brawler** *(optional)* — entry 4855 @ (42.1, 323.2, -42.9) — the way to Archaedas: lone Stonevault Brawler
71. **Uldaman path Grimlok to Archaedas 7** *(optional)* — entry 1 @ (40.8, 308.5, -39) — path anchor: the way from Grimlok to Archaedas (the straight line leaves the mesh)
72. **Stonevault Brawler** *(optional)* — entry 4855 @ (39.4, 311, -39.1) — the way to Archaedas: lone Stonevault Brawler
73. **Uldaman path Grimlok to Archaedas 8** *(optional)* — entry 1 @ (27.9, 309.6, -38.9) — path anchor: the way from Grimlok to Archaedas (the straight line leaves the mesh)
74. **Stonevault Mauler** *(optional)* — entry 7320 @ (25.8, 300.4, -40.3) — the way to Archaedas: two Stonevault Maulers
75. **Stonevault Mauler** *(optional)* — entry 7320 @ (6.9, 278.8, -37.3) — the way to Archaedas: two Stonevault Maulers
76. **Stonevault Mauler** *(optional)* — entry 7320 @ (10.2, 263, -35.6) — the way to Archaedas: a Stonevault Flameweaver and a Stonevault Mauler
77. **Uldaman path Grimlok to Archaedas 11** *(optional)* — entry 1 @ (93.4, 264.8, -26) — path anchor: the way from Grimlok to Archaedas (the straight line leaves the mesh)
78. **Stone Keeper** *(optional)* — entry 4857 @ (99.7, 259.3, -26.4) — the way to Archaedas: lone Stone Keeper
79. **Stone Keeper** *(optional)* — entry 4857 @ (91.4, 277.5, -26.4) — the way to Archaedas: lone Stone Keeper
80. **Stone Keeper** *(optional)* — entry 4857 @ (109.4, 286.1, -26.4) — the way to Archaedas: lone Stone Keeper
81. **Stone Keeper** *(optional)* — entry 4857 @ (117.8, 267.9, -26.4) — the way to Archaedas: lone Stone Keeper
82. **Uldaman path Grimlok to Archaedas 12** *(optional)* — entry 1 @ (117.1, 274.3, -26.2) — path anchor: the way from Grimlok to Archaedas (the straight line leaves the mesh)
83. **Earthen Stonebreaker** *(optional)* — entry 7396 @ (148.1, 287.9, -26.5) — the way to Archaedas: an Earthen Stonebreaker and a Stone Steward
84. **Uldaman path Grimlok to Archaedas 13** *(optional)* — entry 1 @ (163.7, 265.2, -29.1) — path anchor: the way from Grimlok to Archaedas (a leg of 99 yd of path and the straight line leaves the mesh)
85. **Uldaman path Grimlok to Archaedas 14** *(optional)* — entry 1 @ (166.4, 244.9, -29.1) — path anchor: the way from Grimlok to Archaedas (a leg of 99 yd of path and the straight line leaves the mesh)
86. **Uldaman path Grimlok to Archaedas 15** *(optional)* — entry 1 @ (143, 232.2, -41.3) — path anchor: the way from Grimlok to Archaedas (a leg of 99 yd of path and the straight line leaves the mesh)
87. **Earthen Stonebreaker** *(optional)* — entry 7396 @ (122.6, 224.8, -42.4) — the way to Archaedas: four Earthen Stonebreakers, an Earthen Stonecarver and a Stone Steward
88. **Uldaman path Grimlok to Archaedas 16** *(optional)* — entry 1 @ (110.2, 216.8, -43.1) — path anchor: the way from Grimlok to Archaedas (a leg of 90 yd of path and the straight line leaves the mesh)
89. **Uldaman path Grimlok to Archaedas 17** *(optional)* — entry 1 @ (83.7, 206.7, -54.7) — path anchor: the way from Grimlok to Archaedas (a leg of 90 yd of path and the straight line leaves the mesh)
90. **Uldaman path Grimlok to Archaedas 18** *(optional)* — entry 1 @ (66.5, 234.1, -51.9) — path anchor: the way from Grimlok to Archaedas (a leg of 90 yd of path and the straight line leaves the mesh)
91. **Earthen Stonecarver** *(optional)* — entry 7397 @ (62, 247.8, -52.2) — the way to Archaedas: two Earthen Stonebreakers, an Earthen Stonecarver and a Stone Steward
92. **Archaedas** **[event]** — entry 2748 @ (104.3, 272.3, -51.7) — altar click starts encounter
### Zul'Farrak (LFD 24, map 209)

1. **Theka the Martyr** — entry 7272 @ (1778, 859.7, 8.9)
2. **Zul'Farrak path Theka the Martyr to Antu'sul 1** *(optional)* — entry 1 @ (1812.7, 822.4, 9.8) — path anchor: the way from Theka the Martyr to Antu'sul (a leg of 141 yd of path and the straight line leaves the mesh)
3. **Zul'Farrak path Theka the Martyr to Antu'sul 2** *(optional)* — entry 1 @ (1806.8, 768.3, 21.2) — path anchor: the way from Theka the Martyr to Antu'sul (a leg of 141 yd of path and the straight line leaves the mesh)
4. **Sul'lithuz Sandcrawler** *(optional)* — entry 8095 @ (1802.2, 738.7, 14.5) — the way to Antu'sul: lone Sul'lithuz Sandcrawler
5. **Zul'Farrak path Theka the Martyr to Antu'sul 3** *(optional)* — entry 1 @ (1811.1, 704.8, 15.6) — path anchor: the way from Theka the Martyr to Antu'sul (a leg of 70 yd of path)
6. **Antu'sul** — entry 8127 @ (1815.8, 670.4, 15)
7. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 1** *(optional)* — entry 1 @ (1812.2, 708.9, 15.3) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
8. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 2** *(optional)* — entry 1 @ (1806.8, 746.5, 16.6) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
9. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 3** *(optional)* — entry 1 @ (1805.6, 755.4, 20.2) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
10. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 4** *(optional)* — entry 1 @ (1809.1, 795.6, 17.2) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
11. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 5** *(optional)* — entry 1 @ (1811.4, 832.4, 9.3) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
12. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 6** *(optional)* — entry 1 @ (1816.1, 867.9, 9.2) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
13. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 7** *(optional)* — entry 1 @ (1817.1, 904.6, 9.1) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
14. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 8** *(optional)* — entry 1 @ (1844.3, 945.9, 9.2) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
15. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 9** *(optional)* — entry 1 @ (1872.8, 987.3, 9.1) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
16. **Zul'Farrak path Antu'sul to Witch Doctor Zum'rah 10** *(optional)* — entry 1 @ (1896.8, 1014.1, 11.1) — path anchor: the way from Antu'sul to Witch Doctor Zum'rah (a leg of 393 yd of path and the straight line leaves the mesh)
17. **Witch Doctor Zum'rah** — entry 7271 @ (1912.2, 1016.1, 11.6)
18. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 1** *(optional)* — entry 1 @ (1897.4, 1015.6, 11.8) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 169 yd of path and the straight line leaves the mesh)
19. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 2** *(optional)* — entry 1 @ (1856.1, 1057.3, 9.1) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 169 yd of path and the straight line leaves the mesh)
20. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 3** *(optional)* — entry 1 @ (1870.1, 1092.2, 9.2) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 169 yd of path and the straight line leaves the mesh)
21. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 4** *(optional)* — entry 1 @ (1868.8, 1127.8, 13.9) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 169 yd of path and the straight line leaves the mesh)
22. **Dustwraith** *(optional)* — entry 10081 @ (1863.9, 1151.7, 12.9) — the way to Sandfury Executioner: lone Dustwraith
23. **Sandfury Shadowhunter** *(optional)* — entry 7246 @ (1878.7, 1159.7, 9.6) — the way to Sandfury Executioner: lone Sandfury Shadowhunter
24. **Sandfury Witch Doctor** *(optional)* — entry 5650 @ (1863.1, 1200, 9) — the way to Sandfury Executioner: lone Sandfury Witch Doctor
25. **Sandfury Blood Drinker** *(optional)* — entry 5649 @ (1885.6, 1222.5, 9.2) — the way to Sandfury Executioner: lone Sandfury Blood Drinker
26. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 5** *(optional)* — entry 1 @ (1883.9, 1237.3, 17.7) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 80 yd of path and the straight line leaves the mesh)
27. **Zul'Farrak path Witch Doctor Zum'rah to Sandfury Executioner 6** *(optional)* — entry 1 @ (1885.2, 1261.7, 41.4) — path anchor: the way from Witch Doctor Zum'rah to Sandfury Executioner (a leg of 80 yd of path and the straight line leaves the mesh)
28. **Sandfury Executioner** — entry 7274 @ (1886.8, 1289.9, 46) — pyramid top, drops Executioner's Key; encounter=-
29. **Troll Cage** `gameobject` — entry 141070 @ (1890.96, 1294.47, 48.1535) — opened with Executioner's Key - the waves come up the stairs at once
30. **Weegli Blastfuse** — entry 7607 @ (1881.05, 1297.36, 48.419) — once the crew is downstairs: he blows the End Door - first, or he turns hostile with Bly
31. **Sergeant Bly** — entry 7604 @ (1882.89, 1299.27, 48.3843) — after Weegli: Bly and his crew turn hostile
32. **Zul'Farrak path Sergeant Bly to Sergeant Bly 1** *(optional)* — entry 1 @ (1885.4, 1262.2, 41.7) — path anchor: the way from Sergeant Bly to Sergeant Bly (a leg of 112 yd of path and the straight line leaves the mesh)
33. **Zul'Farrak path Sergeant Bly to Sergeant Bly 2** *(optional)* — entry 1 @ (1883.9, 1237, 17.6) — path anchor: the way from Sergeant Bly to Sergeant Bly (a leg of 112 yd of path and the straight line leaves the mesh)
34. **Zul'Farrak path Sergeant Bly to Sergeant Bly 3** *(optional)* — entry 1 @ (1883.9, 1232.4, 15.8) — path anchor: the way from Sergeant Bly to Sergeant Bly (a leg of 112 yd of path and the straight line leaves the mesh)
35. **Zul'Farrak path Sergeant Bly to Sergeant Bly 4** *(optional)* — entry 1 @ (1883.9, 1226.8, 13.5) — path anchor: the way from Sergeant Bly to Sergeant Bly (a leg of 112 yd of path and the straight line leaves the mesh)
36. **Zul'Farrak path Sergeant Bly to Sergeant Bly 5** *(optional)* — entry 1 @ (1883.9, 1215.7, 9.1) — path anchor: the way from Sergeant Bly to Sergeant Bly (a leg of 112 yd of path and the straight line leaves the mesh)
37. **Sergeant Bly** `derived` — entry 7604 @ (1883.82, 1200.83, 8.87) — fought where the crew waits downstairs
38. **Nekrum Gutchewer** **[event]** `script` — entry 7796 (no static spawn) — wave 3
39. **Shadowpriest Sezz'ziz** **[event]** `script` — entry 7275 (no static spawn) — wave 3
40. **Zul'Farrak path Sergeant Bly to Chief Ukorz Sandscalp 1** *(optional)* — entry 1 @ (1873.8, 1197.5, 9) — path anchor: the way from Sergeant Bly to Chief Ukorz Sandscalp (a leg of 72 yd of path and the straight line leaves the mesh)
41. **Zul'Farrak path Sergeant Bly to Chief Ukorz Sandscalp 2** *(optional)* — entry 1 @ (1865.5, 1170.2, 10.8) — path anchor: the way from Sergeant Bly to Chief Ukorz Sandscalp (a leg of 72 yd of path and the straight line leaves the mesh)
42. **End Door** **[door]** `gameobject` — entry 146084 @ (1854.53, 1142.89, 16.0846) — blown by Weegli (opener=7607); Ukorz is behind it
43. **Zul'Farrak path Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp 1** *(optional)* — entry 1 @ (1817.4, 1112, 29.9) — path anchor: the way from Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp (a leg of 184 yd of path and the straight line leaves the mesh)
44. **Zul'Farrak path Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp 2** *(optional)* — entry 1 @ (1782.1, 1080.9, 42.6) — path anchor: the way from Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp (a leg of 184 yd of path and the straight line leaves the mesh)
45. **Zul'Farrak path Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp 3** *(optional)* — entry 1 @ (1753.8, 1047.8, 48.9) — path anchor: the way from Shadowpriest Sezz'ziz to Chief Ukorz Sandscalp (a leg of 184 yd of path and the straight line leaves the mesh)
46. **Chief Ukorz Sandscalp** — entry 7267 @ (1727.5, 1017.3, 54.9) — with Ruuzlu
47. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 1** *(optional)* — entry 1 @ (1754, 1048.1, 48.9) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
48. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 2** *(optional)* — entry 1 @ (1782.6, 1080.4, 42.5) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
49. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 3** *(optional)* — entry 1 @ (1816.1, 1110, 30.5) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
50. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 4** *(optional)* — entry 1 @ (1847.2, 1136.5, 19.6) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
51. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 5** *(optional)* — entry 1 @ (1859.4, 1152.3, 13.9) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
52. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 6** *(optional)* — entry 1 @ (1851.3, 1166, 15.7) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
53. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 7** *(optional)* — entry 1 @ (1829.3, 1183.6, 9.2) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
54. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 8** *(optional)* — entry 1 @ (1806.8, 1163.4, 9.4) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
55. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 9** *(optional)* — entry 1 @ (1782.4, 1144, 9.3) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
56. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 10** *(optional)* — entry 1 @ (1724.3, 1146.4, 9.4) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
57. **Zul'Farrak path Chief Ukorz Sandscalp to Hydromancer Velratha 11** *(optional)* — entry 1 @ (1698, 1169.3, 9.3) — path anchor: the way from Chief Ukorz Sandscalp to Hydromancer Velratha (a leg of 431 yd of path and the straight line leaves the mesh)
58. **Hydromancer Velratha** *(optional)* — entry 7795 @ (1698.2, 1210.7, 9.4)
59. **Gahz'rilla** *(optional)* `unknown` — Mallet summon
### Maraudon - Orange Crystals (LFD 26, map 349)

1. [Foulspore Cavern] **Noxxion** — entry 13282 @ (1130.4, -191.3, -80) — Orange Crystals
2. [Foulspore Cavern] **Razorlash** — entry 12258 @ (978.9, -10.2, -62.5)
### Maraudon - Purple Crystals (LFD 272, map 349)

1. [Wicked Grotto] **Lord Vyletongue** — entry 12236 @ (748.9, -219.6, -47.7) — Purple Crystals
### Maraudon - Pristine Waters (LFD 273, map 349)

1. [Earth Song Falls] **Celebras the Cursed** *(optional)* — entry 12225 @ (726.1, 78, -86.6) — optional/shared, not assigned to a specific 3.3.5 LFD wing (Poison Falls, between outer wings and inner)
2. [Earth Song Falls] **Tinkerer Gizlock** — entry 13601 @ (134.9, -313.7, -173.6) — Earth Song Falls in 3.3.5a (moved to Wicked Grotto only in 4.0.3a)
3. [Earth Song Falls] **Landslide** — entry 12203 @ (356.7, -185.5, -59.8)
4. [Earth Song Falls] **Rotgrip** *(optional)* — entry 13596 @ (42.1, -66, -199.6) — lake
5. [Earth Song Falls] **Princess Theradras** — entry 12201 @ (27.9, 83.2, -124.5)
### Sunken Temple (LFD 28, map 109)

1. **Loro** — entry 5714 @ (-466.7, 24.4, -66.8) — Atal'ai Defender 1/6 — all six required, kill order arbitrary; listed order follows a clockwise route
2. **Gasher** — entry 5713 @ (-528, 59.5, -66.7) — Atal'ai Defender 2/6
3. **Zolo** — entry 5712 @ (-528.6, 130.2, -66.8) — Atal'ai Defender 3/6
4. **Mijan** — entry 5717 @ (-406.2, 131.1, -66.9) — Atal'ai Defender 4/6
5. **Zul'Lor** — entry 5716 @ (-467.4, 166, -66.7) — Atal'ai Defender 5/6
6. **Hukku** — entry 5715 @ (-405.5, 60.5, -67.1) — Atal'ai Defender 6/6 -> Jammal'an shield drops
7. **Jammal'an the Prophet** — entry 5710 @ (-425.9, -86.1, -88.2) — with Ogom the Wretched
8. **Dreamscythe** *(optional)* — entry 5721 @ (-453.5, 137.2, -90.8)
9. **Weaver** *(optional)* — entry 5720 @ (-458.8, 127.7, -91.6)
10. **Morphaz** *(optional)* — entry 5719 @ (-667.6, 103.1, -90.8)
11. **Hazzas** *(optional)* — entry 5722 @ (-667.4, 80.8, -90.8)
12. **Shade of Eranikus** — entry 5709 @ (-658.4, -35.8, -90.8)
13. **Atal'alarion** *(optional)* — entry 8580 @ (-480.4, 96.6, -189.7) — statue puzzle, basement
14. **Avatar of Hakkar** *(optional)* `script` — entry 8443 (no static spawn) — quest event
### Blackrock Depths - Prison (LFD 30, map 230)

1. [Prison] **High Interrogator Gerstahn** — entry 9018 @ (310.6, -146.3, -70.3) — LFD completion boss for Prison
2. [Prison] **Lord Roccor** — entry 9025 @ (615.5, -267.4, -83.6)
3. [Prison] **Houndmaster Grebmar** — entry 9319 @ (607.7, -174.8, -84.5)
4. [Prison] **Ring of Law** **[event]** `unknown` — arena, random boss (Anub'shiah/Eviscerator/Gorosh/Grizzle/Hedrum/Ok'thor)
5. [Prison] **Fineous Darkvire** *(optional)* — entry 9056 @ (963.3, -343.7, -71.7) — Dark Iron Legacy / Shadowforge Key
6. [Prison] **Pyromancer Loregrain** — entry 9024 @ (530.2, -243.9, -43)
7. [Prison] **Bael'Gar** — entry 9016 @ (702.4, 184.5, -72)
8. [Prison] **Lord Incendius** — entry 9017 @ (893.5, -267.1, -71.9)
9. [Prison] **Warder Stilgiss** *(optional)* — entry 9041 @ (823.4, -342.3, -50.1) — with Verek
10. [Prison] **Watchman Doomgrip** *(optional)* `script` — entry 9476 (no static spawn) — event: spawns when relic coffers are opened (12 keys)
### Blackrock Depths - Upper City (LFD 276, map 230)

1. [Upper] **General Angerforge** — entry 9033 @ (652.4, 21.4, -60)
2. [Upper] **Golem Lord Argelmach** — entry 8983 @ (846.8, 16.3, -53.6)
3. [Upper] **Ribbly Screwspigot** *(optional)* — entry 9543 @ (878.5, -167.7, -49.7) — Grim Guzzler
4. [Upper] **Phalanx** *(optional)* — entry 9502 @ (869, -225, -43.7) — Grim Guzzler
5. [Upper] **Hurley Blackbreath** *(optional)* — entry 9537 @ (878.1, -153.1, -49.8) — Grim Guzzler
6. [Upper] **Grim Guzzler back door** **[door]** `gameobject` — entry 170571 @ (870.693, -228.936, -43.7509) — Plugger bar fight / Rocknot event; Bar Door; lock 739 = Grim Guzzler Key (11602); opened by the Plugger bar-fight script
7. [Upper] **Ambassador Flamelash** — entry 9156 @ (1009.8, -239, -61.3)
8. [Upper] **Panzor the Invincible** *(optional)* — entry 8923 @ (1135.5, -163, -74.9) — rare
9. [Upper] **Doom'rel** **[event]** — entry 9039 @ (1281.1, -282.2, -78.1) — Chest of the Seven (7 dwarves sequential)
10. [Upper] **Magmus** — entry 9938 @ (1380.7, -659.3, -92) — Lyceum gauntlet before
11. [Upper] **Emperor Dagran Thaurissan** — entry 9019 @ (1380.2, -831.6, -87.6) — LFD completion boss for Upper City; with Princess Moira Bronzebeard; High Priestess of Thaurissan spawns
### Lower Blackrock Spire (LFD 32, map 229)

1. **Highlord Omokk** — entry 9196 @ (-22.8, -300.7, 31.8)
2. **Shadow Hunter Vosh'gajin** — entry 9236 @ (-121.2, -482.2, 24.7)
3. **War Master Voone** — entry 9237 @ (-17, -459.1, -18.6)
4. **Mother Smolderweb** — entry 10596 @ (-135.5, -565.8, 10.2)
5. **Halycon** *(optional)* — entry 10220 @ (-193.9, -338.1, 64.5)
6. **Quartermaster Zigris** — entry 9736 @ (-190.5, -475.6, 87.4)
7. **Gizrul the Slavener** *(optional)* `script` — entry 10268 (no static spawn) — spawns after Halycon
8. **Overlord Wyrmthalak** — entry 9568 @ (-22.6, -486.2, 90.8)
### Scholomance (LFD 2, map 289)

1. **Kirtonos the Herald** *(optional)* `script` — entry 10506 (no static spawn) — summon (Blood of Innocents)
2. **Jandice Barov** — entry 10503 @ (268.2, 73.6, 95.9)
3. **Rattlegore** — entry 11622 @ (137.1, 171.7, 96) — drops Viewing Room Key
4. **Viewing Room door** **[door]** `gameobject` — entry 175167 @ (174.378, 77.9398, 104.802) — Rattlegore key
5. **Marduk Blackpool** — entry 10433 @ (150.4, 116.2, 104.7)
6. **Vectus** — entry 10432 @ (143.5, 99.1, 104.7)
7. **The Ravenian** — entry 10507 @ (103.3, -1.7, 75.2)
8. **Lord Alexei Barov** — entry 10504 @ (178.7, -91, 70.9)
9. **Instructor Malicia** — entry 10505 @ (86.7, -2, 85.3)
10. **Doctor Theolen Krastinov** — entry 11261 @ (182.2, -95.4, 85.3)
11. **Lorekeeper Polkelt** — entry 10901 @ (274.9, 1.3, 85.3)
12. **Lady Illucia Barov** — entry 10502 @ (266, 0.9, 75.3)
13. **Ras Frostwhisper** — entry 10508 @ (-25.1, 141.3, 83.9)
14. **Darkmaster Gandling** **[event]** — entry 1853 @ (180.8, -5.4, 75.6) — spawns after all six
### Stratholme - Main Gate (LFD 40, map 329)

1. [Live] **Timmy the Cruel** *(optional)* — entry 10808 @ (3614.7, -3187.6, 131.4) — script-spawned in Market Row
2. [Live] **The Unforgiven** *(optional)* — entry 10516 @ (3719.8, -3426.2, 131.8)
3. [Live] **Postmaster Malown** *(optional)* `script` — entry 11143 (no static spawn) — summon via postboxes
4. [Live] **Scarlet Bastion gate** **[door]** `gameobject` — entry 175967 @ (3645.56, -3136.76, 134.76) — Scarlet Key / Crusaders' Square; The Bastion Door; lock 299 = The Scarlet Key (7146)
5. [Live] **Cannon Master Willey** — entry 10997 @ (3573.6, -2937.3, 125.1)
6. [Live] **Crimson Hammersmith** *(optional)* `script` — entry 11120 (no static spawn) — summon
7. [Live] **Archivist Galford** — entry 10811 @ (3456, -3103.4, 136.5)
8. [Live] **Grand Crusader Dathrohan** — entry 10812 @ (3415.8, -3044.5, 136.8) — -> Balnazzar at 50%
### Stratholme - Service Entrance (LFD 274, map 329)

1. [Undead] **Magistrate Barthilas** **[event]** — entry 10435 @ (3663.2, -3619.1, 138) — flees on first contact
2. [Undead] **Stonespine** *(optional)* — entry 10809 @ (4058.9, -3530.3, 122.2) — rare
3. [Undead] **Baroness Anastari** — entry 10436 @ (3855.3, -3715.8, 148.2) — ziggurat 1
4. [Undead] **Nerub'enkan** — entry 10437 @ (3855, -3528.8, 144.3) — ziggurat 2
5. [Undead] **Maleki the Pallid** — entry 10438 @ (4035.8, -3647.8, 135.7) — ziggurat 3 -> Slaughter Square gate opens
6. [Undead] **Magistrate Barthilas** — entry 10435 @ (3663.2, -3619.1, 138) — rematch
7. [Undead] **Ramstein the Gorger** **[event]** `script` — entry 10439 (no static spawn) — after abominations
8. [Undead] **Baron Rivendare** — entry 10440 @ (4035.8, -3336.3, 115.1) — 45-min timer for quest only
### Dire Maul - East (LFD 34, map 429)

1. [East] **Pusillin** **[event]** — entry 14354 @ (86.2, -197.9, -4.1) — chase, Crescent Key
2. [East] **Lethtendris** *(optional)* — entry 14327 @ (-5.5, -441.1, 16.4) — with Pimgib
3. [East] **Hydrospawn** *(optional)* — entry 13280 @ (4.6, -438.4, -60)
4. [East] **Zevrim Thornhoof** *(optional)* — entry 11490 @ (-35, -448, -37.9)
5. [East] **Alzzin door** **[UNSUPPORTED]** — Old Ironbark opens after Zevrim; unsupported: Alzzin door; opened by an Old Ironbark gossip event; no verified door object
6. [East] **Alzzin the Wildshaper** — entry 11492 @ (274.8, -427.3, -120)
### Dire Maul - West (LFD 36, map 429)

1. [West] **Crescent Key door** **[UNSUPPORTED]** — unsupported: Crescent Key door - two candidates (177221; 179550) in this wing; which one is step 1 is unverified
2. [West] **Tendris Warpwood** *(optional)* — entry 11489 @ (14.4, 475.8, -23.3)
3. [West] **Tsu'zee** *(optional)* — entry 11467 @ (128.6, 561.8, -4.3) — rare
4. [West] **Magister Kalendris** *(optional)* — entry 11487 @ (33.1, 575.6, -4.3)
5. [West] **Illyanna Ravenoak** *(optional)* — entry 11488 @ (-14.6, 542.1, 28.6) — with Ferra
6. [West] **Immol'thar** *(optional)* — entry 11496 @ (-38.1, 812.4, -29.5) — 5 pylons
7. [West] **Prince Tortheldrin** — entry 11486 @ (132.6, 625.9, -48.4)
### Dire Maul - North (LFD 38, map 429)

1. [North] **Crescent Key door** **[door]** `gameobject` — entry 179549 @ (351.568, 88.6734, -36.393) — Door 179549; lock 1562 = Crescent Key (18249); the only Crescent Key door within 390 yd of this wing's route
2. [North] **Guard Mol'dar** *(optional)* — entry 14326 @ (410.7, -3.2, -24.6)
3. [North] **Stomper Kreeg** *(optional)* — entry 14322 @ (491.2, 97.4, -2.5)
4. [North] **Guard Fengus** *(optional)* — entry 14321 @ (356.8, 258.3, 11.7)
5. [North] **Guard Slip'kik** *(optional)* — entry 14323 @ (550.4, 533.7, -25.3)
6. [North] **Captain Kromcrush** *(optional)* — entry 14325 @ (627.6, 481.7, 29.5)
7. [North] **Cho'Rush the Observer** *(optional)* — entry 14324 @ (834, 489.5, 37.4)
8. [North] **King Gordok** — entry 11501 @ (828.1, 480.8, 37.3)
### The Headless Horseman (LFD 285, map 189)

1. **Headless Horseman** **[event]** `unknown` — Hallow's End only
### Coren Direbrew (LFD 287, map 230)

1. **Coren Direbrew** **[event]** — entry 23872 @ (891.8, -129.2, -49.7) — Brewfest only
## The Burning Crusade

### The Frost Lord Ahune (LFD 286, map 547, heroic LFD 184)

1. **Lord Ahune** **[event]** `unknown` — Midsummer only
## Vanilla

### The Crown Chemical Co. (LFD 288, map 33)

1. **Apothecary Hummel** **[event]** — entry 36296 @ (-208.1, 2217.4, 79.8) — Love is in the Air only
## The Burning Crusade

### Hellfire Ramparts (LFD 136, map 543, heroic LFD 188)

1. **Watchkeeper Gargolmar** — entry 17306 @ (-1187.2, 1530.5, 68.5)
2. **Vazruden the Herald** — entry 17307 @ (-1378.5, 1698.2, 104.1) — Nazan lands after Vazruden dismounts (script)
3. **Omor the Unscarred** — entry 17308 @ (-1122.3, 1718.4, 89.4)
### Blood Furnace (LFD 137, map 542, heroic LFD 187)

1. **The Maker** — entry 17381 @ (327.2, 137.8, 9.6)
2. **Cell Door Lever** `gameobject` — entry 181982 @ (456.555, 54.3522, 9.61573) — starts the cell waves; Broggok is passive and immune until the fourth cell is cleared
3. **Broggok** **[event]** — entry 17380 @ (455.3, -1.8, 9.6) — the waves start at the lever one step before and are not modeled; the rear door opens after the fourth cell
4. **Keli'dan the Breaker** — entry 17377 @ (326.5, -86, -24.6) — channelers first
### Shattered Halls (LFD 138, map 540, heroic LFD 189)

1. **Grand Warlock Nethekurse** — entry 16807 @ (172.7, 289.6, -8.1)
2. **Gauntlet of Flame** **[event]** `unknown` — archers gauntlet
4. **Warbringer O'mrogg** — entry 16809 @ (375.1, 57.6, -7.2)
5. **Warchief Kargath Bladefist** — entry 16808 @ (231.2, -83.6, 5)
### Slave Pens (LFD 140, map 547, heroic LFD 184)

1. **Slave Pens path start to Mennu 1** *(optional)* — entry 1 @ (92.1, -104.0, -2.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
2. **Slave Pens path start to Mennu 2** *(optional)* — entry 1 @ (43.1, -94.4, -2.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
3. **Slave Pens path start to Mennu 3** *(optional)* — entry 1 @ (11.6, -62.8, -2.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
4. **Slave Pens path start to Mennu 4** *(optional)* — entry 1 @ (-29.4, -41.2, -2.1) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
5. **Slave Pens path start to Mennu 5** *(optional)* — entry 1 @ (-71.9, -12.0, -4.2) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
6. **Slave Pens path start to Mennu 6** *(optional)* — entry 1 @ (-106.6, -21.5, -5.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
7. **Slave Pens path start to Mennu 7** *(optional)* — entry 1 @ (-99.5, -53.5, -1.2) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
8. **Slave Pens path start to Mennu 8** *(optional)* — entry 1 @ (-92.9, -113.7, -3.1) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
9. **Slave Pens west way 1** *(optional)* — entry 1 @ (-86, -154, -2.1) — path anchor: the west side of the cave, out of reach of the two Bogstrok groups by the water (six units each)
10. **Coilfang Slavehandler** *(optional)* — entry 17959 @ (-78.8, -198.4, -3.3) — Slavehandler with a Slave and two Workers on the west side of the cave
11. **Slave Pens west way 2** *(optional)* — entry 1 @ (-78, -226, -2.2) — path anchor: the west side of the cave, out of reach of the two Bogstrok groups by the water (six units each)
12. **Coilfang Slavehandler** *(optional)* — entry 17959 @ (-54.3, -251.3, -3.4) — Slavehandler with a Slave and two Workers on the west side of the cave
13. **Slave Pens west way 3** *(optional)* — entry 1 @ (-40, -275, -0.9) — path anchor: the west side of the cave, out of reach of the two Bogstrok groups by the water (six units each)
14. **Slave Pens path start to Mennu 13** *(optional)* — entry 1 @ (-7.8, -297.1, 2.8) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
15. **Slave Pens path start to Mennu 14** *(optional)* — entry 1 @ (32.0, -323.5, 3.3) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
16. **Slave Pens path start to Mennu 15** *(optional)* — entry 1 @ (79.5, -334.2, 3.3) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
17. **Coilfang Collaborator** *(optional)* — entry 17962 @ (43.2, -362.8, 3) — first group before Mennu (two Collaborators and a Technician); pulled into the corridor out of reach of Mennu's patrol; stand=69/-354/3.3
18. **Coilfang Tempest** *(optional)* — entry 21127 @ (42.2, -378.5, 3) — second group before Mennu (a Tempest; two Collaborators and a Technician); pulled away from Mennu's patrol; stand=60/-359/3
19. **Mennu the Betrayer** — entry 17941 @ (49.5, -380.2, 3) — walks up and down the ramp; pulled into the corridor when he comes by; stand=69/-354/3.3
20. **Slave Pens path Mennu to Rokmar 1** *(optional)* — entry 1 @ (79.5, -334.2, 3.3) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
21. **Slave Pens path Mennu to Rokmar 2** *(optional)* — entry 1 @ (32.0, -323.5, 3.3) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
22. **Slave Pens path Mennu to Rokmar 3** *(optional)* — entry 1 @ (-10.3, -306.7, 2.6) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
23. **Slave Pens path Mennu to Rokmar 4** *(optional)* — entry 1 @ (-10.7, -330.7, -13.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
24. **Slave Pens path Mennu to Rokmar 5** *(optional)* — entry 1 @ (-15.1, -373.3, -13.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
25. **Slave Pens path Mennu to Rokmar 6** *(optional)* — entry 1 @ (-8.6, -425.8, -13.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
26. **Slave Pens path Mennu to Rokmar 7** *(optional)* — entry 1 @ (-41.5, -452.0, -12.8) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
27. **Slave Pens path Mennu to Rokmar 8** *(optional)* — entry 1 @ (-74.7, -472.0, -13.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
28. **Slave Pens path Mennu to Rokmar 9** *(optional)* — entry 1 @ (-126.6, -481.3, -10.4) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
29. **Slave Pens path Mennu to Rokmar 10** *(optional)* — entry 1 @ (-101.0, -516.9, -9.5) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
30. **Slave Pens path Mennu to Rokmar 11** *(optional)* — entry 1 @ (-96.4, -519.8, -2.0) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
31. **Slave Pens path Mennu to Rokmar 12** *(optional)* — entry 1 @ (-74.1, -488.5, 0.1) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
32. **Slave Pens path Mennu to Rokmar 13** *(optional)* `derived` — entry 1 @ (-42.0, -473.8, -1.6) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
33. **Slave Pens path Mennu to Rokmar 14** *(optional)* — entry 1 @ (-11.0, -457.1, 2.6) — path anchor; navmesh route is 87 polygons long so one path query fails (offline A* on mmtile polygons)
34. **Rokmar the Crackler** — entry 17991 @ (18.3, -448.4, 3.1)
35. **Slave Pens path Rokmar to Quagmirran 1** *(optional)* — entry 1 @ (-33.0, -473.3, -1.0) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
36. **Slave Pens path Rokmar to Quagmirran 2** *(optional)* — entry 1 @ (-75.3, -481.7, -1.4) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
37. **Slave Pens path Rokmar to Quagmirran 3** *(optional)* — entry 1 @ (-96.4, -519.8, -2.0) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
38. **Slave Pens path Rokmar to Quagmirran 4** *(optional)* — entry 1 @ (-88.6, -565.4, -1.0) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
39. **Slave Pens path Rokmar to Quagmirran 5** *(optional)* — entry 1 @ (-94.0, -607.8, 10.8) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
40. **Slave Pens path Rokmar to Quagmirran 6** *(optional)* — entry 1 @ (-94.0, -655.6, 23.9) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
41. **Slave Pens path Rokmar to Quagmirran 7** *(optional)* — entry 1 @ (-75.6, -692.8, 41.5) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
42. **Slave Pens path Rokmar to Quagmirran 8** *(optional)* — entry 1 @ (-74.7, -735.9, 40.4) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
43. **Slave Pens path Rokmar to Quagmirran 9** *(optional)* — entry 1 @ (-110.3, -752.5, 37.4) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
44. **Slave Pens path Rokmar to Quagmirran 10** *(optional)* — entry 1 @ (-152.0, -756.9, 37.6) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
45. **Slave Pens path Rokmar to Quagmirran 11** *(optional)* — entry 1 @ (-182.5, -732.2, 37.4) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
46. **Slave Pens path Rokmar to Quagmirran 12** *(optional)* — entry 1 @ (-211.9, -704.9, 34.2) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons)
47. **Slave Pens path Rokmar to Quagmirran 13** *(optional)* — entry 1 @ (-246.8, -688.5, 16.2) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons); the party fights in the pool below the ledge: underwater
48. **Slave Pens path Rokmar to Quagmirran 14** *(optional)* — entry 1 @ (-289.6, -667.3, 10.0) — path anchor; the route crosses the off-mesh link over the gap at (-212 -705) (offline A* on the mmtile polygons); the party fights in the pool below the ledge: underwater
49. **Quagmirran** — entry 17942 @ (-281.1, -667.1, 9.4) — fought in the pool in front of him: underwater
### Underbog (LFD 146, map 546, heroic LFD 186)

1. **Hungarfen** — entry 17770 @ (-121.3, -388.6, 36.9)
2. **Ghaz'an** — entry 18105 @ (193.7, -425, 43.5)
3. **Ghaz'an platform exit (bridge)** *(optional)* — entry 1 @ (213.3, -375.2, 50.5) — path bridge: the way from the platform where Ghaz'an dies to Swamplord leads back by the terrace and the swamp to the land way; the leader walks it only from the platform (near=233/-464/81/70; entry=1 waypoint template that never spawns)
4. **Hungarfen road (bridge)** *(optional)* — entry 1 @ (-98.4, -305.6, 26.8) — path bridge: second leg of the way back from the platform of Ghaz'an (near=213.3/-375.2/50.5/60; entry=1 waypoint template that never spawns)
5. **Swamplord approach (bridge)** *(optional)* — entry 1 @ (220.1, -147.8, -0.4) — path bridge: the land way ends here (the navmesh ends) and the walk to Swamplord goes on up the ramp; a path query to Swamplord alone is partial and from the platform ends in the pond (entry=1 waypoint template that never spawns)
6. **Swamplord Musel'ek** — entry 17826 @ (288.6, -121.8, 29.7) — with Claw
7. **The Black Stalker** — entry 17882 @ (143.4, 9.1, 27.6)
### The Steamvault (LFD 147, map 545, heroic LFD 185)

1. **Hydromancer Thespia** — entry 17797 @ (88.4, -316.1, -7.8)
2. **Mekgineer Steamrigger** — entry 17796 @ (-330.1, -121.5, -8)
3. **Control panels** **[UNSUPPORTED]** — 2 panels behind first two bosses; unsupported: 2 access panels (184125; 184126) open the Main Chambers Door by script; not a door the leader can open
4. **Warlord Kalithresh** — entry 17798 @ (-95.4, -552, 8.3)
### Mana-Tombs (LFD 148, map 557, heroic LFD 179)

1. **Ethereal Scavenger** *(optional)* — entry 18309 @ (-68.0, -31.7, -1.0) — pack at the start, on the way
2. **Ethereal Scavenger** *(optional)* — entry 18309 @ (-97.9, -59.9, -0.8) — pack that joins Pandemonius as adds
3. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-67.7, -67.3, -0.8) — pack that joins Pandemonius as adds
4. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-46.7, -97.8, -0.9) — pack of 7 next to Pandemonius; joins him as adds
5. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-94.0, -104.6, -0.7) — a Sorcerer and a Scavenger that wander together west of Pandemonius and join him when he is pulled; pulled from the north side, out of his reach, once the patrol that passes here is dead; stand=-83/-80/-1.8
6. **Pandemonius** — entry 18341 @ (-68, -118.9, -1.2)
7. **Ethereal Crypt Raider** *(optional)* — entry 18311 @ (-62.6, -171.1, -0.9) — pack of 2 south of Pandemonius
8. **Ethereal Priest** *(optional)* — entry 18317 @ (-64.8, -193.2, -1.8) — pack of 4 on the way to the corridor
9. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-33.0, -197.8, -0.3) — pack of 3 next to the Mana Leech pack
10. **Mana Leech** *(optional)* — entry 19306 @ (-8.8, -227.2, 1.9) — pack on the way to Tavarok
11. **Ethereal Priest** *(optional)* — entry 18317 @ (-32.8, -223.6, -0.2) — pack on the way to Tavarok
12. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-95.5, -239.6, 0.1) — pack of 3 below the corridor
13. **Ethereal Priest** *(optional)* — entry 18317 @ (-111.2, -219.3, -0.2) — pack on the way to Tavarok
14. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-115.3, -199.5, -1.3) — pack on the way to Tavarok
15. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-149.4, -216.7, -0.7) — pack of 3 in the corridor
16. **Ethereal Darkcaster** *(optional)* — entry 18331 @ (-181.6, -217.7, -0.9) — pack of 4 in the corridor
17. **Nexus Terror** *(optional)* — entry 19307 @ (-207.6, -258.5, -1.0) — pack on the way to Tavarok
18. **Ethereal Darkcaster** *(optional)* — entry 18331 @ (-209.6, -245.2, -1.0) — pack on the way to Tavarok
19. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-215.4, -223.4, -0.9) — pack on the way to Tavarok
20. **Ethereal Darkcaster** *(optional)* — entry 18331 @ (-220.1, -177.7, -1.0) — pack of 5 on the way to Tavarok
21. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-255.7, -184.4, -0.9) — pack of 4 with a patrolling Nexus Terror - on the way to Tavarok
22. **Ethereal Darkcaster** *(optional)* — entry 18331 @ (-299.2, -205.6, -1.4) — pair of Darkcasters 30 yd from Tavarok
23. **Tavarok** — entry 18343 @ (-321.7, -222.2, -0.8)
24. **Mana Leech** *(optional)* — entry 19306 @ (-379.8, -215.4, -1.0) — pack of 3 at the start of the west corridor
25. **Nexus Stalker** *(optional)* — entry 18314 @ (-370.8, -197.5, -1.0) — pack of 3 in the west corridor
26. **Ethereal Darkcaster** *(optional)* — entry 18331 @ (-351.8, -168.8, -0.9) — pair beside the west corridor
27. **Ethereal Sorcerer** *(optional)* — entry 18313 @ (-395.8, -168.4, -0.9) — group of 4 in the west corridor - one of them patrols
28. **Nexus Terror** *(optional)* — entry 19307 @ (-372.7, -147.5, -1.0) — single patrolling Nexus Terror
29. **Nexus Stalker** *(optional)* — entry 18314 @ (-370.2, -132.9, -0.9) — pack of 3 in the west corridor
30. **Ethereal Spellbinder** *(optional)* — entry 18312 @ (-370.6, -111.7, -0.9) — pair of Spellbinders in the west corridor
31. **Nexus Terror** *(optional)* — entry 19307 @ (-370.5, -91.9, -1.0) — single Nexus Terror in the west corridor
32. **Ethereal Spellbinder** *(optional)* — entry 18312 @ (-353.0, -70.3, -1.0) — pack on the way to Shaffar
33. **Nexus Stalker** *(optional)* — entry 18314 @ (-389.2, -73.2, -0.9) — pack on the way to Shaffar
34. **Ethereal Spellbinder** *(optional)* — entry 18312 @ (-375.6, -37.7, -0.9) — pack on the way to Shaffar
35. **Nexus Terror** *(optional)* — entry 19307 @ (-372.2, 6.1, 7.9) — single Nexus Terror at the top of the ramp
36. **Ethereal Spellbinder** *(optional)* — entry 18312 @ (-306.7, 8.0, 16.8) — single Spellbinder at the west end of the antechamber
37. **Nexus Terror** *(optional)* — entry 19307 @ (-283.2, -4.0, 16.7) — patrol of 4 in the antechamber
38. **Ethereal Spellbinder** *(optional)* — entry 18312 @ (-261.0, 7.9, 16.8) — pack on the way to Shaffar
39. **Mana Leech** *(optional)* — entry 19306 @ (-227.7, -7.8, 17.0) — pack of 5 south of the way to Shaffar
40. **Mana Leech** *(optional)* — entry 19306 @ (-228.3, 27.7, 17.5) — pack of 5 north of the way to Shaffar
41. **Nexus-Prince Shaffar** — entry 18344 @ (-184.4, 9.3, 16.8)
### Auchenai Crypts (LFD 149, map 558, heroic LFD 178)

1. **Shirrak the Dead Watcher** — entry 18371 @ (-50.9, -163.1, 26.4)
2. **Exarch Maladaar** — entry 18373 @ (68.1, -387.8, 26.6)
### Sethekk Halls (LFD 150, map 556, heroic LFD 180)

1. **Darkweaver Syth** — entry 18472 @ (-144.8, 173.6, 1.8)
3. **Talon King Ikiss** — entry 18473 @ (44.7, 287, 25.2)
### Shadow Labyrinth (LFD 151, map 555, heroic LFD 181)

1. **Ambassador Hellmaw** **[event]** — entry 18731 @ (-156.7, 5, 8.2) — freed after banishers
2. **Blackheart the Inciter** — entry 18667 @ (-328.2, -39.1, 12.7)
3. **Grandmaster Vorpil** — entry 18732 @ (-253.5, -263.6, 17.2)
4. **Murmur** — entry 18708 @ (-157.9, -497.3, 15.9)
### The Mechanar (LFD 172, map 554, heroic LFD 192)

1. **Gatewatcher Gyro-Kill** — entry 19218 @ (85.5, 20.2, 15)
2. **Nethermancer Sepethrea** *(optional)* — entry 19221 @ (326.5, 13.2, 27.9)
3. **Mechano-Lord Capacitus** *(optional)* — entry 19219 @ (208.2, -13, -2.1)
4. **Gatewatcher Iron-Hand** — entry 19710 @ (181.9, -77.1, 0)
5. **Elevator** **[UNSUPPORTED]** — after both gatewatchers; unsupported: elevator (Doodad_FactoryElevator01; a transport) - no door object to open
6. **Pathaleon the Calculator** — entry 19220 @ (139.5, 149.3, 25.7)
### The Botanica (LFD 173, map 553, heroic LFD 191)

1. **Commander Sarannis** *(optional)* — entry 17976 @ (151, 296, -4.6)
2. **Warp Splinter** — entry 17977 @ (63.8, 391.9, -27.9)
3. **Laj** *(optional)* — entry 17980 @ (-204.1, 391.2, -11.2)
4. **Thorngrin the Tender** *(optional)* — entry 17978 @ (4.9, 596.6, -15.1)
5. **High Botanist Freywinn** *(optional)* — entry 17975 @ (116.3, 455.6, -4.9)
### The Arcatraz (LFD 174, map 552, heroic LFD 190)

1. **Zereketh the Unbound** — entry 20870 @ (273.6, -123, -10)
2. **Wrath-Scryer Soccothrates** — entry 20886 @ (136.2, 168.3, 22.5)
3. **Dalliah the Doomsayer** — entry 20885 @ (137.2, 128.5, 22.5)
4. **Warden Mellichar** **[event]** — entry 20904 @ (445.8, -169, 43.6) — cell event -> Harbinger Skyriss
5. **Harbinger Skyriss** **[event]** `script` — entry 20912 (no static spawn) — script-spawned
### The Escape From Durnholde (LFD 170, map 560, heroic LFD 183)

1. **Escape from Durnholde** **[UNSUPPORTED]** — event dungeon: barrels -> Lieutenant Drake -> Captain Skarloc -> Thrall escort -> Epoch Hunter
### The Black Morass (LFD 171, map 269, heroic LFD 182)

1. **The Black Morass** **[UNSUPPORTED]** — event dungeon: 18 waves, Chrono Lord Deja(6) / Temporus(12) / Aeonus(18), protect Medivh
### Magisters' Terrace (LFD 198, map 585, heroic LFD 201)

1. **Selin Fireheart** — entry 24723 @ (242.1, 0.3, 1.8)
2. **Vexallus** — entry 24744 @ (231.4, -214.3, -6.3)
3. **Priestess Delrissa** — entry 24560 @ (126.9, 19.2, -19.9) — council
4. **Kael'thas Sunstrider** — entry 24664 @ (148.5, 187, -16.6)
## Wrath of the Lich King

### Utgarde Keep (LFD 202, map 574, heroic LFD 242)

1. **Dragonflayer Metalworker** *(optional)* — entry 24078 @ (264.4, -59.7, 24.8) — smith in the middle of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8
2. **Dragonflayer Metalworker** *(optional)* — entry 24078 @ (256.1, -40.8, 24.8) — smith on the north side of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8
3. **Dragonflayer Metalworker** *(optional)* — entry 24078 @ (268.9, -73.5, 24.8) — smith behind the pillars on the south side of the first forge room
4. **Dragonflayer Forge Master** — entry 24079 @ (349.6, -39.3, 24.8) — forge master 1 of 3: kill the three in order 1-2-3 - a later one evades until the one before it is engaged
5. **Dragonflayer Forge Master** — entry 24079 @ (385.8, -16.2, 24.8) — forge master 2 of 3: engage only after forge master 1; it evades when pulled earlier
6. **Dragonflayer Forge Master** — entry 24079 @ (347.6, 4.6, 24.7) — forge master 3 of 3: engage only after forge master 2; it evades when pulled earlier
7. **Utgarde Keep path to Keleseth 1** *(optional)* — entry 1 @ (376.0, 97.7, 31.0) — path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)
8. **Enslaved Proto-Drake** *(optional)* — entry 24083 @ (352.6, 152.0, 30.8) — first drake of the kennel hall with its handler beside it; pulled back towards the entrance of the hall; stand=364/126/30.8
9. **Enslaved Proto-Drake** *(optional)* — entry 24083 @ (316.4, 170.3, 30.9) — drake on the west side of the kennel hall, 33 yd from the group of three behind it; stand=344/171/30.8
10. **Proto-Drake Handler** *(optional)* — entry 24082 @ (342.1, 202.5, 30.9) — front handler of the group of three (two handlers and a drake, 10 to 15 yd apart) at the end of the kennel hall; pulled back down the hall; stand=346/175/30.8
11. **Proto-Drake Handler** *(optional)* — entry 24082 @ (327.9, 205.7, 30.9) — second handler of the group of three at the end of the kennel hall; stand=344/183/30.8
12. **Enslaved Proto-Drake** *(optional)* — entry 24083 @ (337.2, 211.3, 30.9) — drake of the group of three at the end of the kennel hall; stand=344/184/30.8
13. **Utgarde Keep path to Keleseth 2** *(optional)* — entry 1 @ (319.0, 233.0, 31.0) — path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)
14. **Prince Keleseth** — entry 23953 @ (193.1, 197.5, 40.8)
15. **Utgarde Keep path to Skarvald 1** *(optional)* — entry 1 @ (97.0, 214.2, 49.5) — path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)
16. **Utgarde Keep path to Skarvald 2** *(optional)* — entry 1 @ (102.1, 104.5, 65.5) — path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)
17. **Utgarde Keep path to Skarvald 3** *(optional)* — entry 1 @ (92.0, 47.3, 109.5) — path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)
18. **Skarvald the Constructor** — entry 24200 @ (109.5, -33.7, 118.9) — with Dalronn the Controller
19. **Dalronn the Controller** — entry 24201 @ (112.023, -40.2865, 118.861) — stands next to Skarvald and fights with him; the encounter is done only when both are dead
20. **Utgarde Keep path to Ingvar 1** *(optional)* — entry 1 @ (240.8, -17.5, 178.5) — path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)
21. **Utgarde Keep path to Ingvar 2** *(optional)* — entry 1 @ (260.0, -65.0, 190.5) — path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)
22. **Utgarde Keep path to Ingvar 3** *(optional)* — entry 1 @ (251.7, -147.0, 190.5) — path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)
23. **Utgarde Keep path to Ingvar 4** *(optional)* — entry 1 @ (161.9, -181.2, 180.5) — path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)
24. **Utgarde Keep path to Ingvar 5** *(optional)* — entry 1 @ (195.5, -242.4, 180.5) — path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)
25. **Ingvar the Plunderer** — entry 23954 @ (242.7, -333.6, 180.6)
### Utgarde Pinnacle (LFD 203, map 575, heroic LFD 205)

1. **Svala Sorrowgrave** **[event]** `script` — entry 26668 (no static spawn) — ritual (script-spawned)
2. **Gortok Palehoof** **[event]** — entry 26687 @ (320.8, -453.1, 104.8) — animal gauntlet
3. **Skadi the Ruthless** **[event]** — entry 26693 @ (343, -507.3, 104.6) — gauntlet + harpoons
4. **King Ymiron** — entry 26861 @ (392.8, -286.8, 109.3)
### The Nexus (LFD 225, map 576, heroic LFD 226)

2. **Mage Hunter Ascendant** *(optional)* — entry 26727 @ (365.0, 151.3, -34.6) — patrol of 3 at the west end of the Commander hall
3. **Mage Hunter Ascendant** *(optional)* — entry 26727 @ (483.9, 151.6, -34.4) — patrol of 3 at the east end of the Commander hall
4. **Mage Hunter Ascendant** *(optional)* — entry 26727 @ (554.1, 116.7, -16.6) — group of 3 before Telestra
5. **Mage Hunter Initiate** *(optional)* — entry 26728 @ (548.2, 60.3, -16.7) — group of 3 on the Telestra platform; its units shoot or pull the party on the way down to the lower ramp
6. **Mage Hunter Ascendant** *(optional)* — entry 26727 @ (520.8, 84.9, -16.0) — group of 4 next to Telestra
7. **Grand Magus Telestra** — entry 26731 @ (494.7, 89.1, -16)
8. **Path Telestra to Anomalus 1** *(optional)* — entry 1 @ (522.9, 48.6, -50.5) — path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)
9. **Path Telestra to Anomalus 2** *(optional)* — entry 1 @ (512.0, 34.7, -50.6) — path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)
10. **Path Telestra to Anomalus 3** *(optional)* — entry 1 @ (541.0, -32.0, -15.0) — path anchor; top of the lower ramp on the walkway polygon (z -15; a point under it is off the mesh); without it the path from anchor 2 to the Azure group ends in a straight line through empty space
11. **Azure Enforcer** *(optional)* — entry 26734 @ (632.9, -24.3, -5.9) — group of 8 in the central hall
12. **Anomalus** — entry 26763 @ (637.7, -289.1, -9.1) — first=26918
13. **Path Anomalus to Ormorok 1** *(optional)* — entry 1 @ (652.1, -215.5, -15.0) — path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)
14. **Path Anomalus to Ormorok 2** *(optional)* — entry 1 @ (543.2, -202.2, -21.0) — path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)
15. **Path Anomalus to Ormorok 3** *(optional)* — entry 1 @ (429.0, -219.8, -14.0) — path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)
16. **Path Anomalus to Ormorok 4** *(optional)* — entry 1 @ (332.6, -267.5, -14.4) — path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)
17. **Ormorok the Tree-Shaper** — entry 26794 @ (265, -225.4, -9)
18. **Telestra's Containment Sphere** `gameobject` — entry 188526 @ (281.923, -25.4521, -16.9398) — selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state
19. **Ormorok's Containment Sphere** `gameobject` — entry 188528 @ (281.783, 15.2074, -16.621) — selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state
20. **Anomalus' Containment Sphere** `gameobject` — entry 188527 @ (322.153, 14.6832, -16.8019) — selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state
21. **Keristrasza** — entry 26723 @ (301.5, -5.5, -15.5) — attackable only after the three spheres are used
### The Oculus (LFD 206, map 578, heroic LFD 211)

1. **Drakos the Interrogator** — entry 27654 @ (947.8, 1045.8, 360.1)
2. **The Oculus** **[UNSUPPORTED]** — vehicle dungeon after Drakos: Varos Cloudstrider -> Mage-Lord Urom -> Ley-Guardian Eregos on drakes
### The Culling of Stratholme (LFD 209, map 595, heroic LFD 210)

1. **The Culling of Stratholme** **[UNSUPPORTED]** — event dungeon: Arthas escort, Meathook -> Salramm -> Chrono-Lord Epoch -> (Infinite Corruptor H) -> Mal'Ganis
### Halls of Stone (LFD 208, map 599, heroic LFD 213)

1. **Krystallus** — entry 27977 @ (1008.6, 759.9, 208.7)
2. **Maiden of Grief** — entry 27975 @ (842.6, 666, 190.1)
3. **Brann Bronzebeard** **[event]** — entry 28070 @ (1077.4, 474.2, 207.8) — Tribunal of Ages escort, opens Sjonnir door
4. **Sjonnir The Ironshaper** — entry 27978 @ (1295.2, 667.2, 189.7)
### Drak'Tharon Keep (LFD 214, map 600, heroic LFD 215)

1. **Drak'Tharon Keep path to den** *(optional)* — entry 1 @ (-360.5, -608.3, 2.5) — path anchor in the lower corridor and 55 yd from the near den group; the leader's own pulls do not reach the den from here
2. **Ghoul Tormentor** **[event]** — entry 26621 @ (-320.5, -645.0, 11.0) — den near group: two Ghoul Tormentors with a Ghoul; pulled from inside the corridor, 24 yd from the way of a patrolling Belcher (an event row: a pull that cannot be made leaves the group to the next row); stand=-346/-625.5/11
3. **Wretched Belcher** **[event]** — entry 26624 @ (-318.2, -640.5, 12.0) — the Belcher that patrols the near half of the den, alone once the near group is dead: the party waits at the end of the corridor, where the tank sees him come by; stand=-339.5/-634.5/11.5
4. **Ghoul Tormentor** — entry 26621 @ (-329.3, -658.4, 11.0) — den far group: Tormentors with a Ghoul/Soulmage/Warrior and a patrolling Belcher of its own; pulled from just outside the corridor, the nearest place with a free line to it; stand=-334/-633/11.5
5. **Ghoul Tormentor** *(optional)* — entry 26621 @ (-307.0, -667.6, 10.5) — den east group of 3, 18 yd from the path to Trollgore
6. **Trollgore** — entry 26630 @ (-266.2, -660.1, 26.5)
7. **Novos the Summoner** **[event]** — entry 26631 @ (-379.3, -737.7, 27.3) — waves; stand=-379/-765/28.5
8. **King Dred** — entry 27483 @ (-544.9, -697, 30.3)
9. **Drak'Tharon Keep path Dred to Tharon'ja 1** *(optional)* — entry 1 @ (-511.0, -720.0, 30.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
10. **Drak'Tharon Keep path Dred to Tharon'ja 2** *(optional)* — entry 1 @ (-479.0, -666.0, 55.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
11. **Drak'Tharon Keep path Dred to Tharon'ja 3** *(optional)* — entry 1 @ (-475.0, -616.0, 73.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
12. **Drak'Tharon Keep path Dred to Tharon'ja 4** *(optional)* — entry 1 @ (-404.0, -606.0, 72.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
13. **Drak'Tharon Keep path Dred to Tharon'ja 5** *(optional)* — entry 1 @ (-306.0, -622.0, 72.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
14. **Drak'Tharon Keep path Dred to Tharon'ja 6** *(optional)* — entry 1 @ (-298.0, -671.0, 98.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
15. **Drak'Tharon Keep path Dred to Tharon'ja 7** *(optional)* — entry 1 @ (-276.0, -714.0, 102.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
16. **Drak'Tharon Keep path Dred to Tharon'ja 8** *(optional)* — entry 1 @ (-247.0, -736.0, 116.0) — path anchor; navmesh route from King Dred to Tharon'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)
17. **The Prophet Tharon'ja** — entry 26632 @ (-236.8, -675.4, 131.9)
### Azjol-Nerub (LFD 204, map 601, heroic LFD 241)

1. **Anub'ar Warrior** — entry 28732 @ (541.3, 701.8, 776.9) — corridor group of 3 (Warrior/Skirmisher/Webspinner) north of the Krik'thir room
2. **Watcher Silthik** — entry 28731 @ (543.8, 665.1, 776.2) — group of 3 with a Skirmisher and a Shadowcaster; first of the three watcher groups before Krik'thir; stand=549.8/691.1/775.7
3. **Watcher Gashra** — entry 28730 @ (526.7, 663.6, 775.8) — group of 3 with a Skirmisher and a Warrior; second of the three watcher groups before Krik'thir; stand=537/688/775.9
4. **Watcher Narjil** — entry 28729 @ (511.8, 666.5, 776.3) — group of 3 with a Shadowcaster and a Warrior; third of the three watcher groups before Krik'thir; stand=527.8/688.5/776.0
5. **Krik'thir the Gatewatcher** — entry 28684 @ (529.6, 646.2, 777.4) — watchers Gashra/Narjil/Silthik first
6. **Azjol-Nerub path Krik'thir to Hadronox 1** *(optional)* — entry 1 @ (529.0, 611.0, 778.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
7. **Azjol-Nerub path Krik'thir to Hadronox 2** *(optional)* — entry 1 @ (531.0, 551.0, 770.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
8. **Azjol-Nerub path Krik'thir to Hadronox 3** *(optional)* — entry 1 @ (542.0, 500.0, 754.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
9. **Anub'ar Crusher** *(optional)* — entry 28922 @ (529.7, 547.1, 731.9) — first of the three Crusher groups above Hadronox (Crusher/Champion/Crypt Fiend); the other two come out of the doors when it is attacked and wait at the bottom of the slope; pulled up the slope; stand=535/522/740.3
10. **Anub'ar Crypt Fiend** *(optional)* — entry 29118 @ (551, 545.2, 731.9) — second Crusher group (Crusher/Crypt Fiend/Necromancer), on the east side; stand=535/525/738.9
11. **Anub'ar Champion** *(optional)* — entry 29117 @ (527.3, 559.5, 732.9) — third Crusher group (Crusher/Champion/Necromancer), on the west side; with the last Crusher dead Hadronox comes up and webs the doors shut; stand=531/533.5/735.1
12. **Azjol-Nerub path Krik'thir to Hadronox 4** *(optional)* — entry 1 @ (587.0, 573.0, 726.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
13. **Azjol-Nerub path Krik'thir to Hadronox 5** *(optional)* — entry 1 @ (612.0, 532.0, 704.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
14. **Azjol-Nerub path Krik'thir to Hadronox 6** *(optional)* — entry 1 @ (561.0, 543.0, 686.0) — path anchor; navmesh route from Krik'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)
15. **Hadronox** *(optional)* — entry 28921 @ (522.5, 544.9, 674.7) — web climb
16. **Azjol-Nerub jump Hadronox to Anub'arak** *(optional)* — entry 1 @ (525.0, 553.0, 645.6) — authored jump into the lake below; the party gathers here and goes down one after another; drop=530/553/288.5
17. **Anub'arak** — entry 29120 @ (551, 248.3, 224)
### Halls of Lightning (LFD 207, map 602, heroic LFD 212)

1. **General Bjarngrim** — entry 28586 @ (1262, -26.9, 33.5) — patrols
2. **Volkhan** — entry 28587 @ (1332.4, -102.1, 56.8)
3. **Ionar** — entry 28546 @ (1082, -261.8, 61.3)
4. **Loken** — entry 28923 @ (1186.5, 33.8, 60.8)
### Gundrak (LFD 216, map 604, heroic LFD 217)

1. **Slad'ran** — entry 29304 @ (1775.1, 675, 129.3)
2. **Moorabi** — entry 29305 @ (1772.5, 809.5, 129.3)
3. **Drakkari Colossus** — entry 29307 @ (1673, 743.5, 143.3)
4. **Altar bridge** **[UNSUPPORTED]** — 3 altars -> bridge to Gal'darah; unsupported: 3 altars (192518-192520) must be used to raise the bridge (193188); altars are not walked
5. **Gal'darah** — entry 29306 @ (1914.8, 743.7, 136.6)
### Violet Hold (LFD 220, map 608, heroic LFD 221)

1. **The Violet Hold** **[UNSUPPORTED]** — event dungeon: 18 waves, 2 random of Erekem/Moragg/Ichoron/Xevozz/Lavanthor/Zuramat, Cyanigosa
### Ahn'kahet: The Old Kingdom (LFD 218, map 619, heroic LFD 219)

1. **Elder Nadox** *(optional)* — entry 29309 @ (679.9, -905.5, 25.7)
2. **Jedoga Shadowseeker** *(optional)* — entry 29310 @ (372.3, -705.3, -0.6)
3. **Prince Taldaram** — entry 29308 @ (528.7, -846, 42) — 2 spheres open door
5. **Herald Volazj** — entry 29311 @ (519.9, -441.8, 26.4)
### The Forge of Souls (LFD 251, map 632, heroic LFD 252)

1. **Bronjahm** — entry 36497 @ (5297.3, 2506.5, 686.2)
2. **Devourer of Souls** — entry 36502 @ (5661.8, 2507.4, 708.9)
### Trial of the Champion (LFD 245, map 650, heroic LFD 249)

1. **Trial of the Champion** **[UNSUPPORTED]** — event dungeon: jousting Grand Champions -> Eadric/Paletress -> The Black Knight
### Pit of Saron (LFD 253, map 658, heroic LFD 254)

1. **Forgemaster Garfrost** — entry 36494 @ (712.1, -215.7, 527.1)
2. **Ick** — entry 36476 @ (852.8, 123.5, 510) — with Krick
3. **Tunnel gauntlet** **[event]** `unknown` — cave-in, run through
4. **Scourgelord Tyrannus** — entry 36794 @ (522.3, 226.4, 548) — with Rimefang
### Halls of Reflection (LFD 255, map 668, heroic LFD 256)

1. **Halls of Reflection** **[UNSUPPORTED]** — event dungeon: 10 waves, Falric(5) / Marwyn(10), Lich King escape

## Heroic-only steps

- Mana-Tombs (heroic LFD 179), step 24: **Yor** *(heroic only)* — summon, quest
- Sethekk Halls (heroic LFD 180), step 2: **Anzu** *(heroic only)* — summon, druid quest
- Shattered Halls (heroic LFD 189), step 3: **Blood Guard Porung** *(heroic only)*
- Gundrak (heroic LFD 217), step 6: **Eck the Ferocious** *(heroic only)*
- Ahn'kahet: The Old Kingdom (heroic LFD 219), step 4: **Amanitar** *(heroic only)*
- The Nexus (heroic LFD 226), step 6: **Commander Stoutbeard** *(heroic only)* — entry 26796 @ (424.5, 186.0, -34.9) — heroic only; the Commander of the first hall as a Horde party meets him (an Alliance party meets Commander Kolurg in his place: the next row); stand=400.5/171.7/-34.9; team=horde
- The Nexus (heroic LFD 226), step 7: **Commander Kolurg** *(heroic only)* — entry 26798 @ (424.5, 186.0, -34.9) — heroic only; the same spawn as an Alliance party meets it (the instance script turns Commander Stoutbeard into Commander Kolurg for an Alliance team); a Horde party has no unit of this entry and passes the row; stand=400.5/171.7/-34.9; team=alliance
- Utgarde Keep (heroic LFD 242), step 14: **Dragonflayer Strategist** *(heroic only)* — entry 23956 @ (221.2, 200.6, 40.9) — heroic only; the Dragonflayer formation of the room (Strategist leading two Runecasters and an Ironhelm; one creature group - pulling the leader brings all four): kill before the prince; Runecasters first or crowd controlled; stand=248.2/203/41

## Heroic pack rows

The walks to the first bosses of these heroic dungeons, and in part to Vazruden, Keli'dan and Ghaz'an, are cut into packs of one to eight units where the spawn groups allow it; the normal route has no such rows (`ALLOWED_DIFFERENCES` in `tools/route_parity.py`). A row stands where one unit of the pack spawns.

- Underbog (heroic LFD 186), step 1: **Underbat** *(optional)* — entry 17724 @ (50.7, -44.2, -2.7) — single Underbat on the way to Hungarfen; usually joined by 1 more unit
- Underbog (heroic LFD 186), step 2: **Underbog Shambler** *(optional)* — entry 17871 @ (59.9, -97.7, -2.7) — pack of 3 (2 Lurker + Shambler) on the way to Hungarfen; the Shambler stands nearest to the way and is pulled first, from where none of them notices the party; stand=62/-71/-2.7
- Underbog (heroic LFD 186), step 3: **Underbat** *(optional)* — entry 17724 @ (56.4, -155.6, -2.7) — pack of 3 (Lurker + Shambler + Underbat) on the way to Hungarfen; the Underbat stands nearest and is pulled first; stand=50/-129/-2.7
- Underbog (heroic LFD 186), step 4: **Underbat** *(optional)* — entry 17724 @ (53.3, -171.2, -3.3) — three Underbats that patrol from here to the north passage: the party waits for them up the road, out of reach of the second patrol; stand=48/-151/-2.7
- Underbog (heroic LFD 186), step 5: **Underbat** *(optional)* — entry 17724 @ (33.9, -229.5, -4.5) — two Underbats that patrol the east side: the party waits for them on cleared ground; stand=40/-177/-3.6
- Underbog (heroic LFD 186), step 6: **Underbog Lurker** *(optional)* — entry 17725 @ (6.1, -176.6, -4.5) — pack of 3 (two Lurkers and an Underbat); stand=33/-180/-4
- Underbog (heroic LFD 186), step 7: **Bog Giant** *(optional)* — entry 17723 @ (10.5, -208.1, -4.5) — single Giant in the middle of the hall; pulled away from the groups around him; stand=28/-188/-4
- Underbog (heroic LFD 186), step 8: **Underbog Lurker** *(optional)* — entry 17725 @ (-18, -205.5, -4.5) — pack of 3 (two Underbats and a Lurker); stand=8/-199/-4.5
- Underbog (heroic LFD 186), step 9: **Underbog Lurker** *(optional)* — entry 17725 @ (-16, -237.3, -4.5) — pack of 3 (two Underbats and a Lurker); stand=-3/-213/-4.5
- Underbog (heroic LFD 186), step 10: **Underbog Lurker** *(optional)* — entry 17725 @ (-51.9, -246.6, -4.5) — pack of 3 (2 Lurker + Shambler) on the way to Hungarfen; stand=-26/-237/-4.5
- Underbog (heroic LFD 186), step 11: **Bog Giant** *(optional)* — entry 17723 @ (-97.9, -348.8, 33.0) — pair of 2 (2 Giant) in front of Hungarfen; they stand 33 yd apart and come together (formation) - pulled from the north so that Hungarfen 38 yd from the nearer Giant stays out of the fight
- Underbog (heroic LFD 186), step 13: **Bog Giant** *(optional)* — entry 17723 @ (5.8, -382.8, 27.1) — single Giant on the way to Ghaz'an; usually joined by 4 more units
- Underbog (heroic LFD 186), step 14: **Bog Giant** *(optional)* — entry 17723 @ (77.6, -384.6, 33.3) — single Giant on the way to Ghaz'an
- Underbog (heroic LFD 186), step 15: **Wrathfin Sentry** *(optional)* — entry 17727 @ (148.1, -424.8, 48.6) — pack of 2 (2 Sentry) on the way to Ghaz'an
- Underbog (heroic LFD 186), step 16: **Murkblood Tribesman** *(optional)* — entry 17728 @ (177.1, -412.5, 48.3) — pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz'an
- Underbog (heroic LFD 186), step 17: **Murkblood Tribesman** *(optional)* — entry 17728 @ (182.3, -390.6, 48.2) — pack of 3 (2 Tribesman + Oracle) on the way to Ghaz'an
- Underbog (heroic LFD 186), step 18: **Wrathfin Warrior** *(optional)* — entry 17735 @ (256.6, -374.5, 72.3) — pack of 4 (2 Tribesman + Healer + Warrior) on the way to Ghaz'an
- Underbog (heroic LFD 186), step 19: **Murkblood Tribesman** *(optional)* — entry 17728 @ (202.3, -389.2, 72.5) — pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz'an
- Underbog (heroic LFD 186), step 20: **Wrathfin Warrior** *(optional)* — entry 17735 @ (163.9, -429.2, 72.4) — pack of 4 (2 Oracle + Tribesman + Warrior) on the way to Ghaz'an
- Blood Furnace (heroic LFD 187), step 1: **Laughing Skull Enforcer** *(optional)* — entry 17370 @ (-4.1, -56.8, -41.3) — pack of 2 (2 Enforcer) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 2: **Hellfire Imp** *(optional)* — entry 17477 @ (8.9, -85.1, -41.3) — pack of 3 (2 Adept + Imp), one of three such packs in the first hall, 20 yd apart; pulled back into the passage; stand=1/-59/-41.3
- Blood Furnace (heroic LFD 187), step 3: **Hellfire Imp** *(optional)* — entry 17477 @ (-10.9, -85.2, -41.3) — pack of 3 (2 Adept + Imp), one of three such packs in the first hall, 20 yd apart; pulled back into the passage; stand=1/-59/-41.3
- Blood Furnace (heroic LFD 187), step 4: **Hellfire Imp** *(optional)* — entry 17477 @ (28.3, -85.5, -41.1) — pack of 3 (2 Adept + Imp), one of three such packs in the first hall, 20 yd apart; stand=3/-82/-41.3
- Blood Furnace (heroic LFD 187), step 5: **Laughing Skull Enforcer** *(optional)* — entry 17370 @ (49.2, -75.6, -40.2) — pack of 2 (2 Enforcer) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 6: **Laughing Skull Enforcer** *(optional)* — entry 17370 @ (194.3, -78.7, 9.7) — pack of 2 (2 Enforcer) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 7: **Hellfire Imp** *(optional)* — entry 17477 @ (227.9, -93.9, 9.6) — pack of 3 (2 Adept + Imp), one of three such packs in the hall, 15 yd apart; a Warlock walks between them; pulled back into the doorway; stand=205/-84.5/9.6
- Blood Furnace (heroic LFD 187), step 8: **Hellfire Imp** *(optional)* — entry 17477 @ (226.4, -71.3, 9.6) — pack of 3 (2 Adept + Imp), one of three such packs in the hall, 15 yd apart; a Warlock walks between them; pulled back into the doorway; stand=205/-84.5/9.6
- Blood Furnace (heroic LFD 187), step 9: **Hellfire Imp** *(optional)* — entry 17477 @ (241.8, -68.4, 9.6) — pack of 3 (2 Adept + Imp), one of three such packs in the hall, 15 yd apart; a Warlock walks between them; stand=219/-82/9.6
- Blood Furnace (heroic LFD 187), step 10: **Laughing Skull Enforcer** *(optional)* — entry 17370 @ (258.5, -30.4, 7.0) — pack of 2 (Enforcer + Legionnaire) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 11: **Laughing Skull Legionnaire** *(optional)* — entry 17626 @ (279.7, 1.4, 8.1) — pack of 2 (Enforcer + Legionnaire) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 12: **Shadowmoon Adept** *(optional)* — entry 17397 @ (317.2, 8.7, 9.6) — pack of 3 (2 Adept + Summoner) on the way to the Maker; usually joined by 1 more unit
- Blood Furnace (heroic LFD 187), step 13: **Laughing Skull Enforcer** *(optional)* — entry 17370 @ (323.2, 28.6, 9.6) — pack of 2 (2 Enforcer) on the way to the Maker
- Blood Furnace (heroic LFD 187), step 14: **Shadowmoon Warlock** *(optional)* — entry 17371 @ (331.3, 69.8, 9.6) — pack of 2 (Technician + Warlock) on the way to the Maker; usually joined by 2 more units
- Blood Furnace (heroic LFD 187), step 16: **Shadowmoon Technician** *(optional)* — entry 17414 @ (448.4, 190.8, 9.6) — single Technician on the way to the cell door lever
- Blood Furnace (heroic LFD 187), step 17: **Shadowmoon Technician** *(optional)* — entry 17414 @ (458.1, 92.7, 9.6) — pack of 3 (2 Technician + Summoner) on the way to the cell door lever
- Blood Furnace (heroic LFD 187), step 18: **Shadowmoon Technician** *(optional)* — entry 17414 @ (479.9, 98.3, 9.6) — pack of 3 (3 Technician) on the way to the cell door lever
- Blood Furnace (heroic LFD 187), step 19: **Shadowmoon Warlock** *(optional)* — entry 17371 @ (472.7, 59.4, 9.6) — pack of 3 (2 Technician + Warlock) on the way to the cell door lever
- Blood Furnace (heroic LFD 187), step 20: **Shadowmoon Warlock** *(optional)* — entry 17371 @ (442.2, 57.0, 9.6) — pack of 3 (2 Warlock + Technician) on the way to the cell door lever
- Blood Furnace (heroic LFD 187), step 23: **Felguard Brute** *(optional)* — entry 18894 @ (455.6, -79.1, 9.6) — pack of 2 (2 Brute) after Broggok on the way to Keli'dan
- Blood Furnace (heroic LFD 187), step 24: **Shadowmoon Warlock** *(optional)* — entry 17371 @ (424.7, -83.9, 9.6) — pack of 8 (7 Imp + Warlock) after Broggok on the way to Keli'dan; linked in one spawn group and cannot be split
- Blood Furnace (heroic LFD 187), step 25: **Felguard Annihilator** *(optional)* — entry 17400 @ (355.3, -163.5, -25.5) — pack of 2 (2 Annihilator) after Broggok on the way to Keli'dan
- Blood Furnace (heroic LFD 187), step 26: **Shadowmoon Warlock** *(optional)* — entry 17371 @ (312.4, -174.9, -25.5) — pack of 3 (2 Annihilator + Warlock) after Broggok on the way to Keli'dan
- Hellfire Ramparts (heroic LFD 188), step 1: **Bonechewer Hungerer** *(optional)* — entry 17259 @ (-1329.6, 1667.1, 68.7) — pack of 2 (2 Hungerer) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 2: **Bonechewer Hungerer** *(optional)* — entry 17259 @ (-1286.7, 1669.9, 68.9) — pack of 2 (2 Hungerer) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 3: **Bonechewer Ravener** *(optional)* — entry 17264 @ (-1273.4, 1668.0, 68.7) — Ravener with two Warhounds that patrol past the next two packs: the party waits for them on cleared ground; stand=-1290/1674/68.6
- Hellfire Ramparts (heroic LFD 188), step 4: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1269.6, 1654.0, 69.1) — pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar, 25 yd from the next one; pulled back to where the patrol died; stand=-1287/1671/68.6
- Hellfire Ramparts (heroic LFD 188), step 5: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1245.0, 1646.4, 67.8) — pack of 3 (2 Archer + Destroyer) on the way to Gargolmar, 30 yd from the next one; pulled back to the place of the pack before; stand=-1270/1659/68.9
- Hellfire Ramparts (heroic LFD 188), step 6: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1242.7, 1616.5, 68.6) — pack of 3 (Archer + Darkcaster + Destroyer) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 7: **Shattered Hand Warhound** *(optional)* — entry 17280 @ (-1254.8, 1590.8, 68.6) — pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 8: **Bonechewer Ripper** *(optional)* — entry 17281 @ (-1265.8, 1562.3, 68.7) — pack of 4 (3 Scryer + Ripper) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 9: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1276.8, 1537.1, 68.6) — pack of 3 (2 Destroyer + Beastmaster) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 10: **Shattered Hand Warhound** *(optional)* — entry 17280 @ (-1223.5, 1468.3, 68.6) — pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar
- Hellfire Ramparts (heroic LFD 188), step 11: **Bonechewer Ravener** *(optional)* — entry 17264 @ (-1223, 1452.5, 68.6) — single Ravener that patrols between the groups in front of Gargolmar: the party waits for him on cleared ground; stand=-1235/1470/68.6
- Hellfire Ramparts (heroic LFD 188), step 12: **Bonechewer Hungerer** *(optional)* — entry 17259 @ (-1206.1, 1440.9, 68.6) — pack of 5 (Destroyer + Darkcaster + Hungerer + 2 Warhound) beside the way to Gargolmar; the Hungerer stands nearest and is pulled first; stand=-1222/1458/68.5
- Hellfire Ramparts (heroic LFD 188), step 13: **Bonechewer Ravener** *(optional)* — entry 17264 @ (-1190.8, 1474.9, 68.5) — second single Ravener, he patrols past the last group in front of Gargolmar; stand=-1212/1462/68.5
- Hellfire Ramparts (heroic LFD 188), step 14: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1184.1, 1485.2, 68.5) — pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar; pulled back behind the corner, with a free line to all three; stand=-1201/1464/68.5
- Hellfire Ramparts (heroic LFD 188), step 16: **Bonechewer Hungerer** *(optional)* — entry 17259 @ (-1207.7, 1533.9, 68.6) — pack of 2 (2 Hungerer) on the way to Vazruden
- Hellfire Ramparts (heroic LFD 188), step 17: **Bonechewer Ripper** *(optional)* — entry 17281 @ (-1240.2, 1565.0, 91.2) — pack of 5 (4 Scryer + Ripper) on the way to Vazruden; linked in one spawn group and cannot be split
- Hellfire Ramparts (heroic LFD 188), step 18: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1259.3, 1597.8, 92.1) — pack of 2 (2 Destroyer) on the way to Vazruden
- Hellfire Ramparts (heroic LFD 188), step 19: **Bleeding Hollow Archer** *(optional)* — entry 17270 @ (-1270.9, 1627.8, 91.8) — pack of 3 (2 Archer + Destroyer) on the way to Vazruden; usually joined by 1 more unit
- Hellfire Ramparts (heroic LFD 188), step 20: **Bonechewer Destroyer** *(optional)* — entry 17271 @ (-1314.6, 1616.0, 91.7) — pack of 3 (2 Archer + Destroyer) on the way to Vazruden
- Hellfire Ramparts (heroic LFD 188), step 22: **Bleeding Hollow Darkcaster** *(optional)* — entry 17269 @ (-1162.4, 1688.9, 91.8) — pack of 2 (2 Darkcaster) on the way to Omor
- The Nexus (heroic LFD 226), step 2: **Alliance Ranger** — entry 26802 @ (389.6, 167.3, -34.9) — group of 3 (two Rangers and a Berserker) before the Commander; pulled back to the west end, out of reach of the Cleric and the Ranger behind it; stand=368/153/-34.4; team=horde
- The Nexus (heroic LFD 226), step 3: **Horde Ranger** — entry 26801 @ (389.6, 167.3, -34.9) — group of 3 (two Rangers and a Berserker) before the Commander; pulled back to the west end, out of reach of the Cleric and the Ranger behind it; stand=368/153/-34.4; team=alliance
- The Nexus (heroic LFD 226), step 4: **Alliance Cleric** — entry 26805 @ (404.3, 181.4, -34.9) — a Cleric and a Ranger between the first group and the Commander, 15 yd from his Clerics: whoever fights them where they stand has him in the fight too; stand=382/162/-34.9; team=horde
- The Nexus (heroic LFD 226), step 5: **Horde Cleric** — entry 26803 @ (404.3, 181.4, -34.9) — a Cleric and a Ranger between the first group and the Commander, 15 yd from his Clerics: whoever fights them where they stand has him in the fight too; stand=382/162/-34.9; team=alliance
