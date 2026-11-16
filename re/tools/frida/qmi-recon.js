// qmi-recon.js - phase 1 recon of CommCenter's QMI stack (bin/bbfrida recon).
// Finds where the BSP (QMI service 0xe2) messages are built/sent, so we can hook the send path next and
// capture the real 0xB001/0xB003/0xB002 bytes as ground truth for tools/bbact (re/BASEBAND.md §5d).
//
// Prints, best effort per module:
//   - loaded modules matching QMI/CommCenter/baseband
//   - exported C symbols matching send/QMI/message in libQMIParserDynamic + friends
//   - ObjC classes + methods matching QMI/Mdl/BSP/CommCenter (the §5d log came from categories pp/pp.qmi,
//     the command drivers live in libCommCenterMCommandDrivers)

function dumpModules() {
	console.log('== modules matching QMI|CommCenter|baseband|Wireless ==');
	Process.enumerateModules().forEach(function (m) {
		if (/qmi|commcenter|baseband|wireless|telephony/i.test(m.name))
			console.log('  ' + m.name + '  base=' + m.base + ' size=' + m.size);
	});
}

function dumpExports(name, re) {
	var m = Process.findModuleByName(name);
	if (!m) {
		console.log('(module not loaded: ' + name + ')');
		return;
	}
	var exps = m.enumerateExports();
	console.log('== ' + name + ': ' + exps.length + ' exports, matching ' + re + ' ==');
	exps.filter(function (e) { return re.test(e.name); }).forEach(function (e) {
		console.log('  ' + e.type + ' ' + e.name + ' @ ' + e.address);
	});
}

function dumpObjC() {
	console.log('== ObjC classes matching QMI|Mdl|BSP|Baseband|Activation ==');
	var seen = 0;
	ObjC.enumerateLoadedClassesSync().forEach(function (mod) {
		mod.classes.forEach(function (cls) {
			if (!/QMI|Mdl|BSP|Baseband|Activation/.test(cls) || seen > 400) return;
			seen++;
			var C = ObjC.classes[cls];
			var methods = C.$ownMethods;
			var hits = methods.filter(function (m) {
				return /ticket|activat|send|qmi|chip|serial|postpone/i.test(m);
			});
			if (hits.length)
				console.log('  ' + cls + ':\n    ' + hits.join('\n    '));
		});
	});
}

dumpModules();
dumpExports('libQMIParserDynamic.dylib', /send|parse|qmi|message/i);
dumpExports('libCommCenterMCommandDrivers.dylib', /ticket|activat|BSP|chip|serial|postpone/i);
dumpExports('libCommCenterBase.dylib', /send|qmi/i);
try { dumpObjC(); } catch (e) { console.log('objc: ' + e); }
console.log('== done ==');
