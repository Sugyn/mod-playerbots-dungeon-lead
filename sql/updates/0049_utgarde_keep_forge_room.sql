-- The Utgarde Keep routes name the smiths of the first forge room, and two of them are pulled into the corridor
-- Replaces the Utgarde Keep and Utgarde Keep routes.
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
(202,574,0,'Utgarde Keep','-',8,'optional','Utgarde Keep path to Keleseth 2',1,319.0,233.0,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',9,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(202,574,0,'Utgarde Keep','-',10,'optional','Utgarde Keep path to Skarvald 1',1,97.0,214.2,49.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',11,'optional','Utgarde Keep path to Skarvald 2',1,102.1,104.5,65.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',12,'optional','Utgarde Keep path to Skarvald 3',1,92.0,47.3,109.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',13,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(202,574,0,'Utgarde Keep','-',14,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(202,574,0,'Utgarde Keep','-',15,'optional','Utgarde Keep path to Ingvar 1',1,240.8,-17.5,178.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',16,'optional','Utgarde Keep path to Ingvar 2',1,260.0,-65.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',17,'optional','Utgarde Keep path to Ingvar 3',1,251.7,-147.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',18,'optional','Utgarde Keep path to Ingvar 4',1,161.9,-181.2,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',19,'optional','Utgarde Keep path to Ingvar 5',1,195.5,-242.4,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(202,574,0,'Utgarde Keep','-',20,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');

-- Utgarde Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(242,574,1,'Utgarde Keep','-',1,'optional','Dragonflayer Metalworker',24078,264.4,-59.7,24.8,'smith in the middle of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(242,574,1,'Utgarde Keep','-',2,'optional','Dragonflayer Metalworker',24078,256.1,-40.8,24.8,'smith on the north side of the first forge room, pulled into the corridor; three Weaponsmiths walk through the room and join whoever fights in it; stand=236/-61.5/24.8'),
(242,574,1,'Utgarde Keep','-',3,'optional','Dragonflayer Metalworker',24078,268.9,-73.5,24.8,'smith behind the pillars on the south side of the first forge room'),
(242,574,1,'Utgarde Keep','-',4,'required','Dragonflayer Forge Master',24079,349.6,-39.3,24.8,'forge master 1 of 3: kill the three in order 1-2-3 - a later one evades until the one before it is engaged'),
(242,574,1,'Utgarde Keep','-',5,'required','Dragonflayer Forge Master',24079,385.8,-16.2,24.8,'forge master 2 of 3: engage only after forge master 1; it evades when pulled earlier'),
(242,574,1,'Utgarde Keep','-',6,'required','Dragonflayer Forge Master',24079,347.6,4.6,24.7,'forge master 3 of 3: engage only after forge master 2; it evades when pulled earlier'),
(242,574,1,'Utgarde Keep','-',7,'optional','Utgarde Keep path to Keleseth 1',1,376.0,97.7,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',8,'optional','Utgarde Keep path to Keleseth 2',1,319.0,233.0,31.0,'path anchor; navmesh route from forge master 3 to Keleseth is 58 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',9,'heroic_only','Dragonflayer Strategist',23956,221.2,200.6,40.9,'heroic only; the Dragonflayer formation of the room (Strategist leading two Runecasters and an Ironhelm; one creature group - pulling the leader brings all four): kill before the prince; Runecasters first or crowd controlled; stand=243.8/202.6/41'),
(242,574,1,'Utgarde Keep','-',10,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(242,574,1,'Utgarde Keep','-',11,'optional','Utgarde Keep path to Skarvald 1',1,97.0,214.2,49.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',12,'optional','Utgarde Keep path to Skarvald 2',1,102.1,104.5,65.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',13,'optional','Utgarde Keep path to Skarvald 3',1,92.0,47.3,109.5,'path anchor; navmesh route from Keleseth to Skarvald is 76 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',14,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(242,574,1,'Utgarde Keep','-',15,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(242,574,1,'Utgarde Keep','-',16,'optional','Utgarde Keep path to Ingvar 1',1,240.8,-17.5,178.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',17,'optional','Utgarde Keep path to Ingvar 2',1,260.0,-65.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',18,'optional','Utgarde Keep path to Ingvar 3',1,251.7,-147.0,190.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',19,'optional','Utgarde Keep path to Ingvar 4',1,161.9,-181.2,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',20,'optional','Utgarde Keep path to Ingvar 5',1,195.5,-242.4,180.5,'path anchor; navmesh route from Dalronn to Ingvar is 79 polygons long (offline A* on mmtile polygons)'),
(242,574,1,'Utgarde Keep','-',21,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (202,242) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 41;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
