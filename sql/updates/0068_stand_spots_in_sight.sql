-- Two stand spots that had no line of sight to their group: the far group of the den of Drak'Tharon Keep, and the last group before Watchkeeper Gargolmar in heroic Hellfire Ramparts
-- Replaces the Hellfire Ramparts, Drak'Tharon Keep and Drak'Tharon Keep routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Hellfire Ramparts
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(188,543,1,'Hellfire Ramparts','-',1,'optional','Bonechewer Hungerer',17259,-1329.6,1667.1,68.7,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',2,'optional','Bonechewer Hungerer',17259,-1286.7,1669.9,68.9,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',3,'optional','Bonechewer Ravener',17264,-1273.4,1668.0,68.7,'Ravener with two Warhounds that patrol past the next two packs: the party waits for them on cleared ground; stand=-1290/1674/68.6'),
(188,543,1,'Hellfire Ramparts','-',4,'optional','Bonechewer Destroyer',17271,-1269.6,1654.0,69.1,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar, 25 yd from the next one; pulled back to where the patrol died; stand=-1287/1671/68.6'),
(188,543,1,'Hellfire Ramparts','-',5,'optional','Bonechewer Destroyer',17271,-1245.0,1646.4,67.8,'pack of 3 (2 Archer + Destroyer) on the way to Gargolmar, 30 yd from the next one; pulled back to the place of the pack before; stand=-1270/1659/68.9'),
(188,543,1,'Hellfire Ramparts','-',6,'optional','Bonechewer Destroyer',17271,-1242.7,1616.5,68.6,'pack of 3 (Archer + Darkcaster + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',7,'optional','Shattered Hand Warhound',17280,-1254.8,1590.8,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',8,'optional','Bonechewer Ripper',17281,-1265.8,1562.3,68.7,'pack of 4 (3 Scryer + Ripper) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',9,'optional','Bonechewer Destroyer',17271,-1276.8,1537.1,68.6,'pack of 3 (2 Destroyer + Beastmaster) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',10,'optional','Shattered Hand Warhound',17280,-1223.5,1468.3,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',11,'optional','Bonechewer Ravener',17264,-1223,1452.5,68.6,'single Ravener that patrols between the groups in front of Gargolmar: the party waits for him on cleared ground; stand=-1235/1470/68.6'),
(188,543,1,'Hellfire Ramparts','-',12,'optional','Bonechewer Hungerer',17259,-1206.1,1440.9,68.6,'pack of 5 (Destroyer + Darkcaster + Hungerer + 2 Warhound) beside the way to Gargolmar; the Hungerer stands nearest and is pulled first; stand=-1222/1458/68.5'),
(188,543,1,'Hellfire Ramparts','-',13,'optional','Bonechewer Ravener',17264,-1190.8,1474.9,68.5,'second single Ravener, he patrols past the last group in front of Gargolmar; stand=-1212/1462/68.5'),
(188,543,1,'Hellfire Ramparts','-',14,'optional','Bonechewer Destroyer',17271,-1184.1,1485.2,68.5,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar; pulled back behind the corner, with a free line to all three; stand=-1201/1464/68.5'),
(188,543,1,'Hellfire Ramparts','-',15,'boss','Watchkeeper Gargolmar',17306,-1187.2,1530.5,68.5,''),
(188,543,1,'Hellfire Ramparts','-',16,'optional','Bonechewer Hungerer',17259,-1207.7,1533.9,68.6,'pack of 2 (2 Hungerer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',17,'optional','Bonechewer Ripper',17281,-1240.2,1565.0,91.2,'pack of 5 (4 Scryer + Ripper) on the way to Vazruden; linked in one spawn group and cannot be split'),
(188,543,1,'Hellfire Ramparts','-',18,'optional','Bonechewer Destroyer',17271,-1259.3,1597.8,92.1,'pack of 2 (2 Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',19,'optional','Bleeding Hollow Archer',17270,-1270.9,1627.8,91.8,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden; usually joined by 1 more unit'),
(188,543,1,'Hellfire Ramparts','-',20,'optional','Bonechewer Destroyer',17271,-1314.6,1616.0,91.7,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',21,'boss','Vazruden the Herald',17307,-1378.5,1698.2,104.1,'Nazan lands after Vazruden dismounts (script)'),
(188,543,1,'Hellfire Ramparts','-',22,'optional','Bleeding Hollow Darkcaster',17269,-1162.4,1688.9,91.8,'pack of 2 (2 Darkcaster) on the way to Omor'),
(188,543,1,'Hellfire Ramparts','-',23,'boss','Omor the Unscarred',17308,-1122.3,1718.4,89.4,'');

-- Drak'Tharon Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(214,600,0,'Drak\'Tharon Keep','-',1,'optional','Drak\'Tharon Keep path to den',1,-360.5,-608.3,2.5,'path anchor in the lower corridor and 55 yd from the near den group; the leader\'s own pulls do not reach the den from here'),
(214,600,0,'Drak\'Tharon Keep','-',2,'event','Ghoul Tormentor',26621,-320.5,-645.0,11.0,'den near group: two Ghoul Tormentors with a Ghoul; pulled from inside the corridor, 24 yd from the way of a patrolling Belcher (an event row: a pull that cannot be made leaves the group to the next row); stand=-346/-625.5/11'),
(214,600,0,'Drak\'Tharon Keep','-',3,'event','Wretched Belcher',26624,-318.2,-640.5,12.0,'the Belcher that patrols the near half of the den, alone once the near group is dead: the party waits at the end of the corridor, where the tank sees him come by; stand=-339.5/-634.5/11.5'),
(214,600,0,'Drak\'Tharon Keep','-',4,'required','Ghoul Tormentor',26621,-329.3,-658.4,11.0,'den far group: Tormentors with a Ghoul/Soulmage/Warrior and a patrolling Belcher of its own; pulled from just outside the corridor, the nearest place with a free line to it; stand=-334/-633/11.5'),
(214,600,0,'Drak\'Tharon Keep','-',5,'optional','Ghoul Tormentor',26621,-307.0,-667.6,10.5,'den east group of 3, 18 yd from the path to Trollgore'),
(214,600,0,'Drak\'Tharon Keep','-',6,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(214,600,0,'Drak\'Tharon Keep','-',7,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves; stand=-379/-765/28.5'),
(214,600,0,'Drak\'Tharon Keep','-',8,'boss','King Dred',27483,-544.9,-697,30.3,''),
(214,600,0,'Drak\'Tharon Keep','-',9,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 1',1,-511.0,-720.0,30.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',10,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 2',1,-479.0,-666.0,55.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',11,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 3',1,-475.0,-616.0,73.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',12,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 4',1,-404.0,-606.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',13,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 5',1,-306.0,-622.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',14,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 6',1,-298.0,-671.0,98.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',15,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 7',1,-276.0,-714.0,102.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',16,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 8',1,-247.0,-736.0,116.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',17,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');

-- Drak'Tharon Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(215,600,1,'Drak\'Tharon Keep','-',1,'optional','Drak\'Tharon Keep path to den',1,-360.5,-608.3,2.5,'path anchor in the lower corridor and 55 yd from the near den group; the leader\'s own pulls do not reach the den from here'),
(215,600,1,'Drak\'Tharon Keep','-',2,'event','Ghoul Tormentor',26621,-320.5,-645.0,11.0,'den near group: two Ghoul Tormentors with a Ghoul; pulled from inside the corridor, 24 yd from the way of a patrolling Belcher (an event row: a pull that cannot be made leaves the group to the next row); stand=-346/-625.5/11'),
(215,600,1,'Drak\'Tharon Keep','-',3,'event','Wretched Belcher',26624,-318.2,-640.5,12.0,'the Belcher that patrols the near half of the den, alone once the near group is dead: the party waits at the end of the corridor, where the tank sees him come by; stand=-339.5/-634.5/11.5'),
(215,600,1,'Drak\'Tharon Keep','-',4,'required','Ghoul Tormentor',26621,-329.3,-658.4,11.0,'den far group: Tormentors with a Ghoul/Soulmage/Warrior and a patrolling Belcher of its own; pulled from just outside the corridor, the nearest place with a free line to it; stand=-334/-633/11.5'),
(215,600,1,'Drak\'Tharon Keep','-',5,'optional','Ghoul Tormentor',26621,-307.0,-667.6,10.5,'den east group of 3, 18 yd from the path to Trollgore'),
(215,600,1,'Drak\'Tharon Keep','-',6,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(215,600,1,'Drak\'Tharon Keep','-',7,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves; stand=-379/-765/28.5'),
(215,600,1,'Drak\'Tharon Keep','-',8,'boss','King Dred',27483,-544.9,-697,30.3,''),
(215,600,1,'Drak\'Tharon Keep','-',9,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 1',1,-511.0,-720.0,30.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',10,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 2',1,-479.0,-666.0,55.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',11,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 3',1,-475.0,-616.0,73.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',12,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 4',1,-404.0,-606.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',13,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 5',1,-306.0,-622.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',14,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 6',1,-298.0,-671.0,98.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',15,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 7',1,-276.0,-714.0,102.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',16,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 8',1,-247.0,-736.0,116.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',17,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (188,214,215) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 57;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
