-- Rollback of 0006_sm_cathedral_nave_packs: puts the previous Scarlet Monastery - Cathedral route back.
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=164;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',1,'optional','High Inquisitor Fairbanks',4542,1158.9,1354.3,30.4,'hidden room'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',2,'boss','Scarlet Commander Mograine',3976,1153.9,1398.4,32.6,'clear whole cathedral first'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',3,'event','High Inquisitor Whitemane',3977,1202.1,1399.1,29.1,'enters + resurrects Mograine (scripted)');
