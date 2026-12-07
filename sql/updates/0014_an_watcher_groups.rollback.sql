-- Rollback of 0014_an_watcher_groups: puts the previous Azjol-Nerub route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(204,601,0,'Azjol-Nerub','-',1,'boss','Krik\'thir the Gatewatcher',28684,529.6,646.2,777.4,'watchers Gashra/Narjil/Silthik first'),
(204,601,0,'Azjol-Nerub','-',2,'optional','Hadronox',28921,522.5,544.9,674.7,'web climb'),
(204,601,0,'Azjol-Nerub','-',3,'boss','Anub\'arak',29120,551,248.3,224,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=204 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 3;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
