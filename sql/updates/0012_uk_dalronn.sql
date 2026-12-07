-- Utgarde Keep: Dalronn the Controller stands next to Skarvald and fights with him; the encounter is done only when both are
-- dead, so he is a boss row of his own after Skarvald.
-- Replaces the Utgarde Keep route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Utgarde Keep (normal)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(202,574,0,'Utgarde Keep','-',1,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(202,574,0,'Utgarde Keep','-',2,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(202,574,0,'Utgarde Keep','-',3,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(202,574,0,'Utgarde Keep','-',4,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');

-- Utgarde Keep (heroic)
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(242,574,1,'Utgarde Keep','-',1,'boss','Prince Keleseth',23953,193.1,197.5,40.8,''),
(242,574,1,'Utgarde Keep','-',2,'boss','Skarvald the Constructor',24200,109.5,-33.7,118.9,'with Dalronn the Controller'),
(242,574,1,'Utgarde Keep','-',3,'boss','Dalronn the Controller',24201,112.023,-40.2865,118.861,'stands next to Skarvald and fights with him; the encounter is done only when both are dead'),
(242,574,1,'Utgarde Keep','-',4,'boss','Ingvar the Plunderer',23954,242.7,-333.6,180.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (202,242) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 8;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
