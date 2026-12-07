-- Rollback of 0010_nexus_containment_spheres: puts the previous The Nexus route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- The Nexus (normal)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(225,576,0,'The Nexus','-',2,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(225,576,0,'The Nexus','-',3,'boss','Anomalus',26763,637.7,-289.1,-9.1,''),
(225,576,0,'The Nexus','-',4,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(225,576,0,'The Nexus','-',5,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'freed after previous three');

-- The Nexus (heroic)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(226,576,1,'The Nexus','-',1,'heroic_only','Commander Kolurg',NULL,NULL,NULL,NULL,'Horde sees Kolurg / Alliance sees Commander Stoutbeard'),
(226,576,1,'The Nexus','-',2,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(226,576,1,'The Nexus','-',3,'boss','Anomalus',26763,637.7,-289.1,-9.1,''),
(226,576,1,'The Nexus','-',4,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(226,576,1,'The Nexus','-',5,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'freed after previous three');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (225,226) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 9;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
