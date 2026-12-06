-- Razorfen Kraul: Roogug's plateau and Aggem Thorncurse are connected only by a long detour (out of the plateau, down the west corridor and round the ramp) that a single path query does not lead along.
-- Adds a path anchor at the corridor junction, the ramp's packs in walk order and a path anchor at the foot of the climb before Aggem Thorncurse.
-- Replaces the Razorfen Kraul route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(16,47,0,'Razorfen Kraul','-',1,'boss','Roogug',6168,2143,1581.6,80.4,''),
(16,47,0,'Razorfen Kraul','-',2,'optional','Roogug plateau exit (bridge)',1,2001,1605,82,'path bridge: Roogug\'s plateau reaches Aggem only by a long detour a single path query does not follow; the way runs to this junction at the west corridor and then south round the ramp (entry=1 waypoint template that never spawns)'),
(16,47,0,'Razorfen Kraul','-',3,'optional','Death\'s Head Adept',4516,2064,1460,67,'ramp west end: first pack of the ramp below the west corridor'),
(16,47,0,'Razorfen Kraul','-',4,'optional','Razorfen Groundshaker',4523,2075,1447,67,'ramp'),
(16,47,0,'Razorfen Kraul','-',5,'optional','Death\'s Head Adept',4516,2100,1437,64,'ramp: a patrolling Rotting Agam\'ar joins'),
(16,47,0,'Razorfen Kraul','-',6,'optional','Razorfen Defender',4442,2118,1436,64,'ramp: three Defenders'),
(16,47,0,'Razorfen Kraul','-',7,'optional','Death\'s Head Adept',4516,2133,1461,66,'ramp east end'),
(16,47,0,'Razorfen Kraul','-',8,'optional','Aggem approach (bridge)',1,2159,1502,67,'path bridge: foot of the climb to the upper deck where Aggem Thorncurse stands (entry=1 waypoint template that never spawns)'),
(16,47,0,'Razorfen Kraul','-',9,'boss','Aggem Thorncurse',4424,2082.3,1463.5,73.2,''),
(16,47,0,'Razorfen Kraul','-',10,'boss','Overlord Ramtusk',4420,2203.1,1640.1,85.9,''),
(16,47,0,'Razorfen Kraul','-',11,'boss','Death Speaker Jargba',4428,2146.4,1411.2,74,''),
(16,47,0,'Razorfen Kraul','-',12,'optional','Earthcaller Halmgar',4842,2118.6,1695.3,80.3,'rare'),
(16,47,0,'Razorfen Kraul','-',13,'boss','Agathelos the Raging',4422,1994.4,1976.4,63.3,''),
(16,47,0,'Razorfen Kraul','-',14,'optional','Blind Hunter',4425,2200.8,1978.2,56.7,'rare'),
(16,47,0,'Razorfen Kraul','-',15,'boss','Charlga Razorflank',4421,2190.4,1864.3,79.1,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=16 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 15;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
