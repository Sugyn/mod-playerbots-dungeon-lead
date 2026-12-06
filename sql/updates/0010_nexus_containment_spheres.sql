-- The Nexus: Keristrasza stays frozen and cannot be attacked until the three Containment Spheres are used, so the route
-- uses them after Ormorok, before Keristrasza.
-- Replaces The Nexus route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- The Nexus (normal)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(225,576,0,'The Nexus','-',2,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(225,576,0,'The Nexus','-',3,'boss','Anomalus',26763,637.7,-289.1,-9.1,''),
(225,576,0,'The Nexus','-',4,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(225,576,0,'The Nexus','-',5,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(225,576,0,'The Nexus','-',6,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(225,576,0,'The Nexus','-',7,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(225,576,0,'The Nexus','-',8,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');

-- The Nexus (heroic)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(226,576,1,'The Nexus','-',1,'heroic_only','Commander Kolurg',NULL,NULL,NULL,NULL,'Horde sees Kolurg / Alliance sees Commander Stoutbeard'),
(226,576,1,'The Nexus','-',2,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(226,576,1,'The Nexus','-',3,'boss','Anomalus',26763,637.7,-289.1,-9.1,''),
(226,576,1,'The Nexus','-',4,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(226,576,1,'The Nexus','-',5,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',6,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',7,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(226,576,1,'The Nexus','-',8,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (225,226) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 15;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
