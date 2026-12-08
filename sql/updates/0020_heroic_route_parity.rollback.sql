-- Rollback of 0020_heroic_route_parity: puts the previous heroic routes of Azjol-Nerub, Drak'Tharon Keep, Mana-Tombs, Slave Pens, The Nexus back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(184,547,1,'Slave Pens','-',1,'boss','Mennu the Betrayer',17941,49.5,-380.2,3,''),
(184,547,1,'Slave Pens','-',2,'boss','Rokmar the Crackler',17991,18.3,-448.4,3.1,''),
(184,547,1,'Slave Pens','-',3,'boss','Quagmirran',17942,-281.1,-667.1,9.4,'');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(179,557,1,'Mana-Tombs','-',1,'boss','Pandemonius',18341,-68,-118.9,-1.2,''),
(179,557,1,'Mana-Tombs','-',2,'boss','Tavarok',18343,-321.7,-222.2,-0.8,''),
(179,557,1,'Mana-Tombs','-',3,'heroic_only','Yor',NULL,NULL,NULL,NULL,'summon, quest'),
(179,557,1,'Mana-Tombs','-',4,'boss','Nexus-Prince Shaffar',18344,-184.4,9.3,16.8,'');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(226,576,1,'The Nexus','-',1,'heroic_only','Commander Kolurg',NULL,NULL,NULL,NULL,'Horde sees Kolurg / Alliance sees Commander Stoutbeard'),
(226,576,1,'The Nexus','-',2,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(226,576,1,'The Nexus','-',3,'boss','Anomalus',26763,637.7,-289.1,-9.1,''),
(226,576,1,'The Nexus','-',4,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(226,576,1,'The Nexus','-',5,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',6,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',7,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(226,576,1,'The Nexus','-',8,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(241,601,1,'Azjol-Nerub','-',1,'boss','Krik\'thir the Gatewatcher',28684,529.6,646.2,777.4,'watchers Gashra/Narjil/Silthik first'),
(241,601,1,'Azjol-Nerub','-',2,'optional','Hadronox',28921,522.5,544.9,674.7,'web climb'),
(241,601,1,'Azjol-Nerub','-',3,'boss','Anub\'arak',29120,551,248.3,224,'');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(215,600,1,'Drak\'Tharon Keep','-',1,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(215,600,1,'Drak\'Tharon Keep','-',2,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves; stand=-379/-765/28.5'),
(215,600,1,'Drak\'Tharon Keep','-',3,'boss','King Dred',27483,-544.9,-697,30.3,''),
(215,600,1,'Drak\'Tharon Keep','-',4,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (179,184,215,226,241) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 22;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
