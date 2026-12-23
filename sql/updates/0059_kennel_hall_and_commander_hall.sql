-- Utgarde Keep gets a row for every group of the kennel hall, which the party walked into without a pull; in heroic The Nexus the two groups before the Commander are required, so that the party never walks past them into him, and the path anchor beside them is gone
-- Replaces the Utgarde Keep, The Nexus and Utgarde Keep routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Utgarde Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(202,574,0,'Utgarde Keep','-',1,'optional','Dragonflayer Metalworker',24078,264.4,-59.7,24.8,'smith in the middle of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(202,574,0,'Utgarde Keep','-',2,'optional','Dragonflayer Metalworker',24078,256.1,-40.8,24.8,'smith on the north side of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(202,574,0,'Utgarde Keep','-',3,'optional','Dragonflayer Metalworker',24078,268.9,-73.5,24.8,'smith behind the pillars on the south side of the first forge room'),
(202,574,0,'Utgarde Keep','-',4,'required','Dragonflayer Forge Master',24079,349.6,-39.3,24.8,'forge master 1 of 3: kill the three in order 1-2-3 - a later one evades until the one before it is engaged'),
(202,574,0,'Utgarde Keep','-',5,'required','Dragonflayer Forge Master',24079,385.8,-16.2,24.8,'forge master 2 of 3: engage only after forge master 1; it evades when pulled earlier'),
(202,574,0,'Utgarde Keep','-',6,'required','Dragonflayer Forge Master',24079,347.6,4.6,24.7,'forge master 3 of 3: engage only after forge master 2; it evades when pulled earlier'),
(202,574,0,'Utgarde Keep','-',7,'optional','Utgarde Keep path to Keleseth 1',1,376.0,97.7,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',8,'optional','Enslaved Proto-Drake',24083,352.6,152.0,30.8,'first drake of the kennel hall with its handler beside it; pulled back towards the entrance of the hall; stand=364/126/30.8'),
(202,574,0,'Utgarde Keep','-',9,'optional','Enslaved Proto-Drake',24083,316.4,170.3,30.9,'drake on the west side of the kennel hall, 33 yd from the group of three behind it; stand=344/171/30.8'),
(202,574,0,'Utgarde Keep','-',10,'optional','Proto-Drake Handler',24082,342.1,202.5,30.9,'front handler of the group of three (two handlers and a drake, 10 to 15 yd apart) at the end of the kennel hall; pulled back down the hall; stand=346/175/30.8'),
(202,574,0,'Utgarde Keep','-',11,'optional','Proto-Drake Handler',24082,327.9,205.7,30.9,'second handler of the group of three at the end of the kennel hall; stand=344/183/30.8'),
(202,574,0,'Utgarde Keep','-',12,'optional','Enslaved Proto-Drake',24083,337.2,211.3,30.9,'drake of the group of three at the end of the kennel hall; stand=344/184/30.8'),
(202,574,0,'Utgarde Keep','-',13,'optional','Utgarde Keep path to Keleseth 2',1,319.0,233.0,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',14,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(202,574,0,'Utgarde Keep','-',15,'optional','Utgarde Keep path to Skarvald 1',1,97.0,214.2,49.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',16,'optional','Utgarde Keep path to Skarvald 2',1,102.1,104.5,65.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',17,'optional','Utgarde Keep path to Skarvald 3',1,92.0,47.3,109.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',18,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(202,574,0,'Utgarde Keep','-',19,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(202,574,0,'Utgarde Keep','-',20,'optional','Utgarde Keep path to Ingvar 1',1,240.8,-17.5,178.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',21,'optional','Utgarde Keep path to Ingvar 2',1,260.0,-65.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',22,'optional','Utgarde Keep path to Ingvar 3',1,251.7,-147.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',23,'optional','Utgarde Keep path to Ingvar 4',1,161.9,-181.2,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',24,'optional','Utgarde Keep path to Ingvar 5',1,195.5,-242.4,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',25,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');

-- The Nexus
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(226,576,1,'The Nexus','-',1,'optional','Mage Hunter Ascendant',26727,365.0,151.3,-34.6,'patrol of 3 at the west end of the Commander hall'),
(226,576,1,'The Nexus','-',2,'required','Alliance Ranger',26802,389.6,167.3,-34.9,'group of 3 (two Rangers and a Berserker) before the Commander; pulled back to the west end, out of reach of the Cleric and the Ranger behind it; stand=368/153/-34.4; team=horde'),
(226,576,1,'The Nexus','-',3,'required','Horde Ranger',26801,389.6,167.3,-34.9,'group of 3 (two Rangers and a Berserker) before the Commander; pulled back to the west end, out of reach of the Cleric and the Ranger behind it; stand=368/153/-34.4; team=alliance'),
(226,576,1,'The Nexus','-',4,'required','Alliance Cleric',26805,404.3,181.4,-34.9,'a Cleric and a Ranger between the first group and the Commander, 15 yd from his Clerics: whoever fights them where they stand has him in the fight too; stand=382/162/-34.9; team=horde'),
(226,576,1,'The Nexus','-',5,'required','Horde Cleric',26803,404.3,181.4,-34.9,'a Cleric and a Ranger between the first group and the Commander, 15 yd from his Clerics: whoever fights them where they stand has him in the fight too; stand=382/162/-34.9; team=alliance'),
(226,576,1,'The Nexus','-',6,'heroic_only','Commander Stoutbeard',26796,424.5,186.0,-34.9,'heroic only; the Commander of the first hall as a Horde party meets him (an Alliance party meets Commander Kolurg in his place: the next row); stand=400.5/171.7/-34.9; team=horde'),
(226,576,1,'The Nexus','-',7,'heroic_only','Commander Kolurg',26798,424.5,186.0,-34.9,'heroic only; the same spawn as an Alliance party meets it (the instance script turns Commander Stoutbeard into Commander Kolurg for an Alliance team); a Horde party has no unit of this entry and passes the row; stand=400.5/171.7/-34.9; team=alliance'),
(226,576,1,'The Nexus','-',8,'optional','Mage Hunter Ascendant',26727,483.9,151.6,-34.4,'patrol of 3 at the east end of the Commander hall'),
(226,576,1,'The Nexus','-',9,'optional','Mage Hunter Ascendant',26727,554.1,116.7,-16.6,'group of 3 before Telestra'),
(226,576,1,'The Nexus','-',10,'optional','Mage Hunter Initiate',26728,548.2,60.3,-16.7,'group of 3 on the Telestra platform; its units shoot or pull the party on the way down to the lower ramp'),
(226,576,1,'The Nexus','-',11,'optional','Mage Hunter Ascendant',26727,520.8,84.9,-16.0,'group of 4 next to Telestra'),
(226,576,1,'The Nexus','-',12,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(226,576,1,'The Nexus','-',13,'optional','Path Telestra to Anomalus 1',1,522.9,48.6,-50.5,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',14,'optional','Path Telestra to Anomalus 2',1,512.0,34.7,-50.6,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',15,'optional','Path Telestra to Anomalus 3',1,541.0,-32.0,-15.0,'path anchor; top of the lower ramp on the walkway polygon (z -15; a point under it is off the mesh); without it the path from anchor 2 to the Azure group ends in a straight line through empty space'),
(226,576,1,'The Nexus','-',16,'optional','Azure Enforcer',26734,632.9,-24.3,-5.9,'group of 8 in the central hall'),
(226,576,1,'The Nexus','-',17,'boss','Anomalus',26763,637.7,-289.1,-9.1,'first=26918'),
(226,576,1,'The Nexus','-',18,'optional','Path Anomalus to Ormorok 1',1,652.1,-215.5,-15.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',19,'optional','Path Anomalus to Ormorok 2',1,543.2,-202.2,-21.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',20,'optional','Path Anomalus to Ormorok 3',1,429.0,-219.8,-14.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',21,'optional','Path Anomalus to Ormorok 4',1,332.6,-267.5,-14.4,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',22,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(226,576,1,'The Nexus','-',23,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',24,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',25,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(226,576,1,'The Nexus','-',26,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');

-- Utgarde Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(242,574,1,'Utgarde Keep','-',1,'optional','Dragonflayer Metalworker',24078,264.4,-59.7,24.8,'smith in the middle of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(242,574,1,'Utgarde Keep','-',2,'optional','Dragonflayer Metalworker',24078,256.1,-40.8,24.8,'smith on the north side of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(242,574,1,'Utgarde Keep','-',3,'optional','Dragonflayer Metalworker',24078,268.9,-73.5,24.8,'smith behind the pillars on the south side of the first forge room'),
(242,574,1,'Utgarde Keep','-',4,'required','Dragonflayer Forge Master',24079,349.6,-39.3,24.8,'forge master 1 of 3: kill the three in order 1-2-3 - a later one evades until the one before it is engaged'),
(242,574,1,'Utgarde Keep','-',5,'required','Dragonflayer Forge Master',24079,385.8,-16.2,24.8,'forge master 2 of 3: engage only after forge master 1; it evades when pulled earlier'),
(242,574,1,'Utgarde Keep','-',6,'required','Dragonflayer Forge Master',24079,347.6,4.6,24.7,'forge master 3 of 3: engage only after forge master 2; it evades when pulled earlier'),
(242,574,1,'Utgarde Keep','-',7,'optional','Utgarde Keep path to Keleseth 1',1,376.0,97.7,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',8,'optional','Enslaved Proto-Drake',24083,352.6,152.0,30.8,'first drake of the kennel hall with its handler beside it; pulled back towards the entrance of the hall; stand=364/126/30.8'),
(242,574,1,'Utgarde Keep','-',9,'optional','Enslaved Proto-Drake',24083,316.4,170.3,30.9,'drake on the west side of the kennel hall, 33 yd from the group of three behind it; stand=344/171/30.8'),
(242,574,1,'Utgarde Keep','-',10,'optional','Proto-Drake Handler',24082,342.1,202.5,30.9,'front handler of the group of three (two handlers and a drake, 10 to 15 yd apart) at the end of the kennel hall; pulled back down the hall; stand=346/175/30.8'),
(242,574,1,'Utgarde Keep','-',11,'optional','Proto-Drake Handler',24082,327.9,205.7,30.9,'second handler of the group of three at the end of the kennel hall; stand=344/183/30.8'),
(242,574,1,'Utgarde Keep','-',12,'optional','Enslaved Proto-Drake',24083,337.2,211.3,30.9,'drake of the group of three at the end of the kennel hall; stand=344/184/30.8'),
(242,574,1,'Utgarde Keep','-',13,'optional','Utgarde Keep path to Keleseth 2',1,319.0,233.0,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',14,'heroic_only','Dragonflayer Strategist',23956,221.2,200.6,40.9,'heroic only; the Dragonflayer formation of the room (Strategist leading two Runecasters and an Ironhelm; one creature group - pulling the leader brings all four): kill before the prince; Runecasters first or crowd controlled; stand=248.2/203/41'),
(242,574,1,'Utgarde Keep','-',15,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(242,574,1,'Utgarde Keep','-',16,'optional','Utgarde Keep path to Skarvald 1',1,97.0,214.2,49.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',17,'optional','Utgarde Keep path to Skarvald 2',1,102.1,104.5,65.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',18,'optional','Utgarde Keep path to Skarvald 3',1,92.0,47.3,109.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',19,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(242,574,1,'Utgarde Keep','-',20,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(242,574,1,'Utgarde Keep','-',21,'optional','Utgarde Keep path to Ingvar 1',1,240.8,-17.5,178.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',22,'optional','Utgarde Keep path to Ingvar 2',1,260.0,-65.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',23,'optional','Utgarde Keep path to Ingvar 3',1,251.7,-147.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',24,'optional','Utgarde Keep path to Ingvar 4',1,161.9,-181.2,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',25,'optional','Utgarde Keep path to Ingvar 5',1,195.5,-242.4,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',26,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (202,226,242) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 77;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
