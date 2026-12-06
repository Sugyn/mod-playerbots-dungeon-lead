-- Rollback of 0016_mt_pack_rows: puts the previous Mana-Tombs route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(148,557,0,'Mana-Tombs','-',1,'optional','Ethereal Scavenger',18309,-68.0,-31.7,-1.0,'pack at the start, on the way'),
(148,557,0,'Mana-Tombs','-',2,'optional','Ethereal Scavenger',18309,-97.9,-59.9,-0.8,'pack that joins Pandemonius as adds'),
(148,557,0,'Mana-Tombs','-',3,'optional','Ethereal Sorcerer',18313,-67.7,-67.3,-0.8,'pack that joins Pandemonius as adds'),
(148,557,0,'Mana-Tombs','-',4,'optional','Ethereal Sorcerer',18313,-46.7,-97.8,-0.9,'pack of 7 next to Pandemonius; joins him as adds'),
(148,557,0,'Mana-Tombs','-',5,'boss','Pandemonius',18341,-68,-118.9,-1.2,''),
(148,557,0,'Mana-Tombs','-',6,'optional','Mana Leech',19306,-8.8,-227.2,1.9,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',7,'optional','Ethereal Priest',18317,-32.8,-223.6,-0.2,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',8,'optional','Ethereal Priest',18317,-111.2,-219.3,-0.2,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',9,'optional','Ethereal Sorcerer',18313,-115.3,-199.5,-1.3,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',10,'optional','Nexus Terror',19307,-207.6,-258.5,-1.0,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',11,'optional','Ethereal Darkcaster',18331,-209.6,-245.2,-1.0,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',12,'optional','Ethereal Sorcerer',18313,-215.4,-223.4,-0.9,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',13,'boss','Tavarok',18343,-321.7,-222.2,-0.8,''),
(148,557,0,'Mana-Tombs','-',15,'optional','Ethereal Spellbinder',18312,-353.0,-70.3,-1.0,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',16,'optional','Nexus Stalker',18314,-389.2,-73.2,-0.9,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',17,'optional','Ethereal Spellbinder',18312,-375.6,-37.7,-0.9,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',18,'optional','Ethereal Spellbinder',18312,-261.0,7.9,16.8,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',19,'boss','Nexus-Prince Shaffar',18344,-184.4,9.3,16.8,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=148 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 18;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
