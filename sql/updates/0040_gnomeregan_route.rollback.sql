-- Rollback of 0040_gnomeregan_route: puts the previous Gnomeregan route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(14,90,0,'Gnomeregan','-',1,'optional','Viscous Fallout',7079,-471.4,48.5,-208,'Hall of Gears'),
(14,90,0,'Gnomeregan','-',2,'event','Blastmaster Emi Shortfuse',7998,-514.9,-138.5,-152.4,'Grubbis event (script-spawned Grubbis)'),
(14,90,0,'Gnomeregan','-',3,'event','Grubbis',7361,NULL,NULL,NULL,''),
(14,90,0,'Gnomeregan','-',4,'boss','Electrocutioner 6000',6235,-552,502.9,-216.7,''),
(14,90,0,'Gnomeregan','-',5,'boss','Crowd Pummeler 9-60',6229,-889.1,360.7,-272.5,''),
(14,90,0,'Gnomeregan','-',6,'optional','Dark Iron Ambassador',6228,-718.1,565.2,-289.1,'rare'),
(14,90,0,'Gnomeregan','-',7,'boss','Mekgineer Thermaplugg',7800,-531.3,670.2,-325.2,'buttons must be pressed during fight (scripted)');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=14 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 7;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
