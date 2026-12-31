/*
 *    Copyright 2026 Michael Behrens
 *    Copyright 2026 Kai Pastor
 *
 *    This file is part of OpenOrienteering.
 *
 *    OpenOrienteering is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    OpenOrienteering is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU General Public License for more details.
 *
 *    You should have received a copy of the GNU General Public License
 *    along with OpenOrienteering.  If not, see <http://www.gnu.org/licenses/>.
 */


#include <algorithm>
#include <clocale>
#include <initializer_list>

#include <QtGlobal>
#include <QtTest>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLatin1String>
#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <QVarLengthArray>

#include "cli.h"
#include "global.h"
#include "test_config.h"

using namespace OpenOrienteering;


namespace {

/**
 * Transform input to an array of mutable C strings and call cli.
 */
int execCli(std::initializer_list<const char*> args)
{
	// assuming serial execution
	static QVarLengthArray<QByteArray, 10> storage;
	static QVarLengthArray<char*, 10> argv;
	storage.resize(args.size());
	std::copy(begin(args), end(args), storage.begin());
	argv.resize(storage.size());
	std::transform(storage.begin(), storage.end(), argv.begin(), [](auto &arg) {
		return arg.data();
	});
	return cli::main(int(argv.size()), argv.data());
}

}  // namespace



class CliTest : public QObject
{
	Q_OBJECT
	
private slots:
	void initTestCase()
	{
		setlocale(LC_NUMERIC, "C");
		doStaticInitializations();
		
		// Register a Qt search path for test data
		QDir::addSearchPath(QLatin1String("testdata"),
		                    QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR))
		                        .absoluteFilePath(QLatin1String("data")));
	}
	
	
	void testNoSubcommand()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli"}),
		    cli::NoCommand
		);
	}
	
	
	void testNonexistingSubcommand()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "nonexistingsubcommand"}),
		    cli::InvalidOption
		);
	}
	
	
	void testExportMissingInput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "export", "-o", "out.pdf"}),
		    cli::MissingOptions
		);
	}
	
	
	void testExportMissingOutput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "export", "-i", "in.omap"}),
		    cli::MissingOptions
		);
	}
	
	
	void testExportInvalidInput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "export", "-i", "nonexistent.omap", "-o", "out.pdf"}),
		    cli::OtherError
		);
	}
	
	
	void testExportPdf()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.pdf");
		
		int result = execCli({
		    "mapper", "--cli", "export",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--full-map"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testExportPng()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.png");
		
		int result = execCli({
		    "mapper", "--cli", "export",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--full-map"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testExportFullMapFlag()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QString output = temp_dir.path() + QLatin1String("/output.pdf");
		
		int result = execCli({
		    "mapper", "--cli", "export",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--full-map"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testSaveAsMissingInput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "save-as", "-o", "out.omap"}),
		    cli::MissingOptions
		);
	}
	
	
	void testSaveAsMissingOutput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "save-as", "-i", "in.omap"}),
		    cli::MissingOptions
		);
	}
	
	
	void testSaveAsInvalidInput()
	{
		QCOMPARE(
		    execCli({"mapper", "--cli", "save-as", "-i", "nonexistent.omap", "-o", "out.omap"}),
		    cli::OtherError
		);
	}
	
	
	void testSaveAsOmapToXmap()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.xmap");
		
		int result = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit()
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testSaveAsXmapToOmap()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString xmap = temp_dir.path() + QLatin1String("/intermediate.xmap");
		QString omap = temp_dir.path() + QLatin1String("/output.omap");
		
		int r1 = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", xmap.toLocal8Bit()
		});
		QCOMPARE(r1, cli::NoError);
		QVERIFY(QFile::exists(xmap));
		
		int r2 = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", xmap.toLocal8Bit(),
		    "-o", omap.toLocal8Bit()
		});
		QCOMPARE(r2, cli::NoError);
		QVERIFY(QFile::exists(omap));
		QVERIFY(QFileInfo(omap).size() > 0);
	}
	
	
	void testSaveAsOmapToOcd()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.ocd");
		
		int result = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit()
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testSaveAsWithFormatId()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.xmap");
		
		int result = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--output-format", "XML"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testExportFormatIdOverridesExtension()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		// Write a PNG to a file named .pdf
		QString output = temp_dir.path() + QLatin1String("/output.pdf");
		
		int result = execCli({
		    "mapper", "--cli", "export",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--output-format", "png",
		    "--full-map"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testSaveAsFormatIdOverridesExtension()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		// Write XML format to a non-native file extension
		QString output = temp_dir.path() + QLatin1String("/output.foo");
		
		int result = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--output-format", "XML"
		});
		QCOMPARE(result, cli::NoError);
		QVERIFY(QFile::exists(output));
		QVERIFY(QFileInfo(output).size() > 0);
	}
	
	
	void testExportRejectsNativeFormatId()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.foo");
		
		int result = execCli({
		    "mapper", "--cli", "export",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--output-format", "XML"
		});
		QCOMPARE(result, cli::OtherError);
	}
	
	
	void testSaveAsRejectsUnknownFormatId()
	{
		QTemporaryDir temp_dir;
		QVERIFY(temp_dir.isValid());
		
		auto input = QLatin1String("testdata:/barrier.omap");
		QVERIFY(QFileInfo::exists(input));
		
		QString output = temp_dir.path() + QLatin1String("/output.omap");
		
		int result = execCli({
		    "mapper", "--cli", "save-as",
		    "-i", input.data(),
		    "-o", output.toLocal8Bit(),
		    "--output-format", "nonexistingformat"
		});
		QCOMPARE(result, cli::OtherError);
	}
};


/*
 * We don't need a real GUI window.
 * 
 * But we discovered QTBUG-58768 macOS: Crash when using QPrinter
 * while running with "minimal" platform plugin.
 */
#ifndef Q_OS_MACOS
namespace  {
auto Q_DECL_UNUSED qpa_selected = qputenv("QT_QPA_PLATFORM", "offscreen");  // clazy:exclude=non-pod-global-static
}
#endif


QTEST_APPLESS_MAIN(CliTest)
#include "cli_t.moc"  // IWYU pragma: keep
