-- Scarlet Monastery Cathedral: the nave's groups, the north and south lanes included, are route stops before the hidden room and Mograine.
-- Adds seven nave pulls in walk order before the High Inquisitor Fairbanks step.
-- Replaces the Scarlet Monastery - Cathedral route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',1,'optional','Scarlet Centurion',4301,1061.5,1386,30,'nave entrance: south pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',2,'optional','Scarlet Centurion',4301,1061.5,1410.5,30,'nave entrance: north pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',3,'optional','Scarlet Champion',4302,1087,1392,30,'nave west: central group'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',4,'optional','Scarlet Centurion',4301,1100,1422,30,'nave: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',5,'optional','Scarlet Champion',4302,1103,1380,30,'nave: south lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',6,'optional','Scarlet Champion',4302,1127,1393,30,'nave east: central group'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',7,'optional','Scarlet Champion',4302,1124,1415,30,'nave east: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',8,'optional','High Inquisitor Fairbanks',4542,1158.9,1354.3,30.4,'hidden room'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',9,'boss','Scarlet Commander Mograine',3976,1153.9,1398.4,32.6,'clear whole cathedral first'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',10,'event','High Inquisitor Whitemane',3977,1202.1,1399.1,29.1,'enters + resurrects Mograine (scripted)');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=164 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 10;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
