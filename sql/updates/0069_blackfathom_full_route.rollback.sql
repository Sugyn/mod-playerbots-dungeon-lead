-- Rollback of 0069_blackfathom_full_route: puts the previous Blackfathom Deeps route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Blackfathom Deeps
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(10,48,0,'Blackfathom Deeps','-',1,'boss','Ghamoo-ra',4887,-442.4,211.8,-52.6,''),
(10,48,0,'Blackfathom Deeps','-',2,'optional','Blackfathom Sea Witch',4805,-353.7,338.6,-53.8,'the way to Gelihast: lone Blackfathom Sea Witch'),
(10,48,0,'Blackfathom Deeps','-',3,'optional','Blackfathom Sea Witch',4805,-342.6,354,-53.9,'the way to Gelihast: lone Blackfathom Sea Witch'),
(10,48,0,'Blackfathom Deeps','-',4,'optional','Blackfathom Deeps path Ghamoo-ra to Gelihast 1',1,-334.7,378.4,-52.7,'path anchor: the way from Ghamoo-ra to Gelihast (a leg of 76 yd of path and the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',5,'optional','Lady Sarevess',4831,-299.9,413.8,-57.1,'side cavern'),
(10,48,0,'Blackfathom Deeps','-',6,'boss','Gelihast',6243,-412.7,40.9,-48.1,''),
(10,48,0,'Blackfathom Deeps','-',7,'optional','Blindlight Oracle',4820,-435.8,38.4,-48.3,'the way to Lorgus Jett: lone Blindlight Oracle'),
(10,48,0,'Blackfathom Deeps','-',8,'optional','Blindlight Oracle',4820,-436.2,20.9,-48,'the way to Lorgus Jett: lone Blindlight Oracle'),
(10,48,0,'Blackfathom Deeps','-',9,'optional','Blindlight Muckdweller',4819,-461,9,-48,'the way to Lorgus Jett: two Blindlight Muckdwellers'),
(10,48,0,'Blackfathom Deeps','-',10,'optional','Blackfathom Deeps path Gelihast to Lorgus Jett 1',1,-489.2,-0.3,-46.1,'path anchor: the way from Gelihast to Lorgus Jett (a leg of 61 yd of path)'),
(10,48,0,'Blackfathom Deeps','-',11,'optional','Blackfathom Sea Witch',4805,-518.2,-9.5,-43.2,'the way to Lorgus Jett: lone Blackfathom Sea Witch'),
(10,48,0,'Blackfathom Deeps','-',12,'boss','Lorgus Jett',12902,-622.4,-86.9,-39.9,'3 possible spawns'),
(10,48,0,'Blackfathom Deeps','-',13,'optional','Baron Aquanis',12876,NULL,NULL,NULL,'quest summon'),
(10,48,0,'Blackfathom Deeps','-',14,'optional','Old Serra\'kis',4830,-746.7,-169.4,-50.6,'underwater'),
(10,48,0,'Blackfathom Deeps','-',15,'boss','Twilight Lord Kelris',4832,-818.8,-155.6,-25.8,''),
(10,48,0,'Blackfathom Deeps','-',16,'event','Altar candles',NULL,NULL,NULL,NULL,'light 4 braziers -> waves -> spawns Aku\'mai'),
(10,48,0,'Blackfathom Deeps','-',17,'optional','Blackfathom Deeps path Twilight Lord Kelris to Aku\'mai 1',1,-822.6,-167.4,-23.3,'path anchor: the way from Twilight Lord Kelris to Aku\'mai (a leg of 69 yd of path and the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',18,'optional','Blackfathom Deeps path Twilight Lord Kelris to Aku\'mai 2',1,-818.7,-201.8,-25.6,'path anchor: the way from Twilight Lord Kelris to Aku\'mai (a leg of 69 yd of path and the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',19,'optional','Aku\'mai Snapjaw',4825,-829.4,-220,-25.8,'the way to Aku\'mai: lone Aku\'mai Snapjaw'),
(10,48,0,'Blackfathom Deeps','-',20,'optional','Aku\'mai Snapjaw',4825,-828.8,-253,-26.2,'the way to Aku\'mai: lone Aku\'mai Snapjaw'),
(10,48,0,'Blackfathom Deeps','-',21,'optional','Blackfathom Deeps path Altar candles to Aku\'mai 1',1,-835.4,-269.8,-26.1,'path anchor: the way from Altar candles to Aku\'mai (a leg of 106 yd of path and the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',22,'optional','Blackfathom Deeps path Altar candles to Aku\'mai 2',1,-838,-313,-32.6,'path anchor: the way from Altar candles to Aku\'mai (a leg of 106 yd of path and the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',23,'optional','Aku\'mai Snapjaw',4825,-840.9,-356.6,-33.8,'the way to Aku\'mai: lone Aku\'mai Snapjaw'),
(10,48,0,'Blackfathom Deeps','-',24,'optional','Aku\'mai Snapjaw',4825,-852.5,-407.6,-34,'the way to Aku\'mai: lone Aku\'mai Snapjaw'),
(10,48,0,'Blackfathom Deeps','-',25,'optional','Blackfathom Deeps path Altar candles to Aku\'mai 3',1,-857.7,-419.7,-33.3,'path anchor: the way from Altar candles to Aku\'mai (the straight line leaves the mesh)'),
(10,48,0,'Blackfathom Deeps','-',26,'event','Aku\'mai',4829,-848.4,-453.9,-33.9,'script-spawned');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=10 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 26;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
