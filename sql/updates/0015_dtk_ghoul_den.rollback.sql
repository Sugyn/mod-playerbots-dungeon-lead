-- Rollback of 0015_dtk_ghoul_den: puts the previous Drak'Tharon Keep route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(214,600,0,'Drak\'Tharon Keep','-',1,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(214,600,0,'Drak\'Tharon Keep','-',2,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves'),
(214,600,0,'Drak\'Tharon Keep','-',3,'boss','King Dred',27483,-544.9,-697,30.3,''),
(214,600,0,'Drak\'Tharon Keep','-',4,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=214 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 4;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
