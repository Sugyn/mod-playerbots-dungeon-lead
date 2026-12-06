-- Rollback of 0011_bf_broggok_lever: puts the previous Blood Furnace route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Blood Furnace (normal)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(137,542,0,'Blood Furnace','-',1,'boss','The Maker',17381,327.2,137.8,9.6,''),
(137,542,0,'Blood Furnace','-',2,'event','Broggok',17380,455.3,-1.8,9.6,'cell waves lever'),
(137,542,0,'Blood Furnace','-',3,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');

-- Blood Furnace (heroic)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(187,542,1,'Blood Furnace','-',1,'boss','The Maker',17381,327.2,137.8,9.6,''),
(187,542,1,'Blood Furnace','-',2,'event','Broggok',17380,455.3,-1.8,9.6,'cell waves lever'),
(187,542,1,'Blood Furnace','-',3,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (137,187) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 6;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
