-- Mana-Tombs: the packs that stand on the way (the corridors after Pandemonius, the approach to Tavarok, the west corridor, the antechamber and the Mana Leech packs before Nexus-Prince Shaffar) are optional route steps, so each is pulled with its own readiness check instead of being met by walking into it.
-- Replaces the Mana-Tombs route.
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
(148,557,0,'Mana-Tombs','-',6,'optional','Ethereal Crypt Raider',18311,-62.6,-171.1,-0.9,'pack of 2 south of Pandemonius'),
(148,557,0,'Mana-Tombs','-',7,'optional','Ethereal Priest',18317,-64.8,-193.2,-1.8,'pack of 4 on the way to the corridor'),
(148,557,0,'Mana-Tombs','-',8,'optional','Ethereal Sorcerer',18313,-33.0,-197.8,-0.3,'pack of 3 next to the Mana Leech pack'),
(148,557,0,'Mana-Tombs','-',9,'optional','Mana Leech',19306,-8.8,-227.2,1.9,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',10,'optional','Ethereal Priest',18317,-32.8,-223.6,-0.2,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',11,'optional','Ethereal Sorcerer',18313,-95.5,-239.6,0.1,'pack of 3 below the corridor'),
(148,557,0,'Mana-Tombs','-',12,'optional','Ethereal Priest',18317,-111.2,-219.3,-0.2,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',13,'optional','Ethereal Sorcerer',18313,-115.3,-199.5,-1.3,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',14,'optional','Ethereal Sorcerer',18313,-149.4,-216.7,-0.7,'pack of 3 in the corridor'),
(148,557,0,'Mana-Tombs','-',15,'optional','Ethereal Darkcaster',18331,-181.6,-217.7,-0.9,'pack of 4 in the corridor'),
(148,557,0,'Mana-Tombs','-',16,'optional','Nexus Terror',19307,-207.6,-258.5,-1.0,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',17,'optional','Ethereal Darkcaster',18331,-209.6,-245.2,-1.0,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',18,'optional','Ethereal Sorcerer',18313,-215.4,-223.4,-0.9,'pack on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',19,'optional','Ethereal Darkcaster',18331,-220.1,-177.7,-1.0,'pack of 5 on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',20,'optional','Ethereal Sorcerer',18313,-255.7,-184.4,-0.9,'pack of 4 with a patrolling Nexus Terror - on the way to Tavarok'),
(148,557,0,'Mana-Tombs','-',21,'optional','Ethereal Darkcaster',18331,-299.2,-205.6,-1.4,'pair of Darkcasters 30 yd from Tavarok'),
(148,557,0,'Mana-Tombs','-',22,'boss','Tavarok',18343,-321.7,-222.2,-0.8,''),
(148,557,0,'Mana-Tombs','-',24,'optional','Mana Leech',19306,-379.8,-215.4,-1.0,'pack of 3 at the start of the west corridor'),
(148,557,0,'Mana-Tombs','-',25,'optional','Nexus Stalker',18314,-370.8,-197.5,-1.0,'pack of 3 in the west corridor'),
(148,557,0,'Mana-Tombs','-',26,'optional','Ethereal Darkcaster',18331,-351.8,-168.8,-0.9,'pair beside the west corridor'),
(148,557,0,'Mana-Tombs','-',27,'optional','Ethereal Sorcerer',18313,-395.8,-168.4,-0.9,'group of 4 in the west corridor - one of them patrols'),
(148,557,0,'Mana-Tombs','-',28,'optional','Nexus Terror',19307,-372.7,-147.5,-1.0,'single patrolling Nexus Terror'),
(148,557,0,'Mana-Tombs','-',29,'optional','Nexus Stalker',18314,-370.2,-132.9,-0.9,'pack of 3 in the west corridor'),
(148,557,0,'Mana-Tombs','-',30,'optional','Ethereal Spellbinder',18312,-370.6,-111.7,-0.9,'pair of Spellbinders in the west corridor'),
(148,557,0,'Mana-Tombs','-',31,'optional','Nexus Terror',19307,-370.5,-91.9,-1.0,'single Nexus Terror in the west corridor'),
(148,557,0,'Mana-Tombs','-',32,'optional','Ethereal Spellbinder',18312,-353.0,-70.3,-1.0,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',33,'optional','Nexus Stalker',18314,-389.2,-73.2,-0.9,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',34,'optional','Ethereal Spellbinder',18312,-375.6,-37.7,-0.9,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',35,'optional','Nexus Terror',19307,-372.2,6.1,7.9,'single Nexus Terror at the top of the ramp'),
(148,557,0,'Mana-Tombs','-',36,'optional','Ethereal Spellbinder',18312,-306.7,8.0,16.8,'single Spellbinder at the west end of the antechamber'),
(148,557,0,'Mana-Tombs','-',37,'optional','Nexus Terror',19307,-283.2,-4.0,16.7,'patrol of 4 in the antechamber'),
(148,557,0,'Mana-Tombs','-',38,'optional','Ethereal Spellbinder',18312,-261.0,7.9,16.8,'pack on the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',39,'optional','Mana Leech',19306,-227.7,-7.8,17.0,'pack of 5 south of the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',40,'optional','Mana Leech',19306,-228.3,27.7,17.5,'pack of 5 north of the way to Shaffar'),
(148,557,0,'Mana-Tombs','-',41,'boss','Nexus-Prince Shaffar',18344,-184.4,9.3,16.8,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=148 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 40;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
