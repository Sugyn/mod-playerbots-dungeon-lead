-- Rollback of 0004_rfk_roogug_aggem_path: puts the previous Razorfen Kraul route back.
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=16;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(16,47,0,'Razorfen Kraul','-',1,'boss','Roogug',6168,2143,1581.6,80.4,''),
(16,47,0,'Razorfen Kraul','-',2,'boss','Aggem Thorncurse',4424,2082.3,1463.5,73.2,''),
(16,47,0,'Razorfen Kraul','-',3,'boss','Overlord Ramtusk',4420,2203.1,1640.1,85.9,''),
(16,47,0,'Razorfen Kraul','-',4,'boss','Death Speaker Jargba',4428,2146.4,1411.2,74,''),
(16,47,0,'Razorfen Kraul','-',5,'optional','Earthcaller Halmgar',4842,2118.6,1695.3,80.3,'rare'),
(16,47,0,'Razorfen Kraul','-',6,'boss','Agathelos the Raging',4422,1994.4,1976.4,63.3,''),
(16,47,0,'Razorfen Kraul','-',7,'optional','Blind Hunter',4425,2200.8,1978.2,56.7,'rare'),
(16,47,0,'Razorfen Kraul','-',8,'boss','Charlga Razorflank',4421,2190.4,1864.3,79.1,'');
