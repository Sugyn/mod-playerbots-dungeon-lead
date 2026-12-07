-- Blood Furnace: Broggok is passive and immune until the four cell waves are cleared, and the waves start from the
-- lever in front of his room, so the route pulls the lever before Broggok.
-- Replaces the Blood Furnace route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Blood Furnace (normal)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(137,542,0,'Blood Furnace','-',1,'boss','The Maker',17381,327.2,137.8,9.6,''),
(137,542,0,'Blood Furnace','-',2,'use','Cell Door Lever',181982,456.555,54.3522,9.61573,'starts the cell waves; Broggok is passive and immune until the fourth cell is cleared'),
(137,542,0,'Blood Furnace','-',3,'event','Broggok',17380,455.3,-1.8,9.6,'the waves start at the lever one step before and are not modeled; the rear door opens after the fourth cell'),
(137,542,0,'Blood Furnace','-',4,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');

-- Blood Furnace (heroic)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(187,542,1,'Blood Furnace','-',1,'boss','The Maker',17381,327.2,137.8,9.6,''),
(187,542,1,'Blood Furnace','-',2,'use','Cell Door Lever',181982,456.555,54.3522,9.61573,'starts the cell waves; Broggok is passive and immune until the fourth cell is cleared'),
(187,542,1,'Blood Furnace','-',3,'event','Broggok',17380,455.3,-1.8,9.6,'the waves start at the lever one step before and are not modeled; the rear door opens after the fourth cell'),
(187,542,1,'Blood Furnace','-',4,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (137,187) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 8;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
