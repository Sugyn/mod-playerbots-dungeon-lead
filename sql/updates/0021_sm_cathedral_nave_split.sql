-- Scarlet Monastery Cathedral: the nave, the south side and the north room are cleared in small pulls. Seven nave groups the route skipped (the west south and north groups, the abbot and monk group north of the centre, the two centre abbots, the centre east group, the south east group and the east north group), the south side of Mograine's platform (the champion that patrols beside it, the wizard and centurion group with a champion, and a single monk), the three north room groups and three path anchors are optional route steps, in a west to east order that ends on the north lane. The anchors keep the walks to the south side and to the north room away from Mograine. The instance script calls every pack within 80 yards of Mograine into his fight, so the south side and the north room are cleared before him. The hidden room (Fairbanks) is walked after the bosses, because the walk to it from the north room passes Mograine. The east monk row replaces the east champion row, which can fall back to the side champion south of Mograine.
-- Replaces the Scarlet Monastery - Cathedral route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',1,'optional','Scarlet Centurion',4301,1061.5,1386,30,'nave entrance: south pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',2,'optional','Scarlet Centurion',4301,1061.5,1410.5,30,'nave entrance: north pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',3,'optional','Scarlet Chaplain',4299,1078.9,1377.9,30.4,'nave west: south group with two chaplains and a centurion'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',4,'optional','Scarlet Chaplain',4299,1079.3,1417.2,30.4,'nave west: north group with a chaplain and a centurion (a wizard patrols)'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',5,'optional','Scarlet Abbot',4303,1093.9,1405.2,30.4,'nave west: abbot and monk north of the centre'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',6,'optional','Scarlet Champion',4302,1087,1392,30,'nave west: central group'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',7,'optional','Scarlet Centurion',4301,1100,1422,30,'nave: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',8,'optional','Scarlet Abbot',4303,1107,1403.8,30.4,'nave centre: two abbots'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',9,'optional','Scarlet Champion',4302,1103,1380,30,'nave: south lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',10,'optional','Scarlet Champion',4302,1119,1403.4,30.4,'nave centre east: abbot and monk with a champion'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',11,'optional','Scarlet Wizard',4300,1123.1,1377.7,30.4,'nave south east: wizard and centurion'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',12,'optional','Scarlet Monk',4540,1131.2,1390.6,30.4,'nave east: monk and champion (a monk row; a champion row can fall back to the side champion south of Mograine)'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',13,'optional','Scarlet Abbot',4303,1131.2,1405.1,30.4,'nave east: abbot and monk north of the centre'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',14,'optional','Scarlet Champion',4302,1124,1415,30,'nave east: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',15,'optional','Path nave to south side 1',1,1128,1375,31.3,'path anchor on the south lane beside the platform; 35 yd from Mograine'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',16,'optional','Scarlet Champion',4302,1138.5,1369.4,30.4,'south side: the champion that patrols beside the platform; alone and 33 yd from Mograine'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',17,'optional','Scarlet Wizard',4300,1137.7,1341.9,30.4,'south side: wizard and centurion with a champion; Mograine otherwise calls them into his fight'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',18,'optional','Scarlet Monk',4540,1166.9,1340.4,31.6,'south side east end: a single monk; Fairbanks room is behind the secret door'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',19,'optional','Path south side to nave 1',1,1110,1395,31,'path anchor back to the nave; the direct way north passes the platform 14 yd from Mograine'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',20,'optional','Path nave to north room 1',1,1128,1424,31.2,'path anchor on the north lane; a direct way from the east half of the nave to the north room passes 24 to 26 yd from Mograine and the way through this anchor at least 31 yd (offline navmesh check)'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',21,'optional','Scarlet Wizard',4300,1136.4,1451.2,30.4,'north room west: two wizards (one patrols) a chaplain and a centurion; Mograine pulls them otherwise'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',22,'optional','Scarlet Champion',4302,1160.3,1438.3,30.4,'north room east: champion and two monks; Mograine pulls them otherwise'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',23,'optional','Scarlet Chaplain',4299,1159.6,1456.7,30.4,'north room east: chaplain and monk at the far wall; Mograine pulls them otherwise'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',24,'boss','Scarlet Commander Mograine',3976,1153.9,1398.4,32.6,'clear the nave and the south side and the north room first; encounter=-'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',25,'event','High Inquisitor Whitemane',3977,1202.1,1399.1,29.1,'enters + resurrects Mograine (scripted)'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',26,'optional','High Inquisitor Fairbanks',4542,1158.9,1354.3,30.4,'hidden room; after the bosses so that the walk to it does not pull Mograine');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=164 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 26;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
