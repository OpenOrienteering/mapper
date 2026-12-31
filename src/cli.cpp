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

#include "cli.h"

#include <cstdio>
#include <memory>
// IWYU pragma: no_include <vector>

#include <Qt>
#include <QtGlobal>
#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QLatin1String>
#include <QList>
#include <QMarginsF>
#include <QPainter>
#include <QRectF>  // IWYU pragma: no_forward_declare QRectF
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVarLengthArray>

#include "core/map.h"
#include "fileformats/file_format.h"
#include "fileformats/file_format_registry.h"
#include "fileformats/file_import_export.h"

#ifdef QT_PRINTSUPPORT_LIB
#include <QPageLayout>
#include <QPrinter>

#include "core/map_printer.h"
#endif


namespace OpenOrienteering {

namespace cli {

namespace {

/**
 * A convenience wrapper for QCommandLineParser.
 */
class MapperCommandLineParser : public QCommandLineParser
{
public:
	template<class T>
	using not_null = T;
	
	QVarLengthArray<not_null<QCommandLineOption const*>, 10> mandatory_options = { {} };
	
	QCommandLineOption help_option { QString::fromLatin1("help") }; // placeholder
	
	CliError cli_error = NoError;
	
	/**
	 * Parse arguments, and handle errors or help requests in a common way.
	 * 
	 * Side effect: The member variable `cli_error` is set to `UnknownOption`
	 * for errors and to `NoError` otherwise.
	 * 
	 * @return false for errors and help requests, and true for regular args.
	 */
	bool parseOrReport(const QStringList& args)
	{
		cli_error = NoError;
		if (!parse(args))
		{
			cli_error = UnknownOption;
			fprintf(stderr, "Error: '%s'.", qPrintable(errorText()));
			fputs("\n\n", stderr);
		}
		if (!positionalArguments().isEmpty())
		{
			cli_error = UnknownOption;
			auto unused_args = positionalArguments().join(QLatin1String("', '"));
			fprintf(stderr, "Error: Unexpected arguments: '%s'.", qPrintable(unused_args));
			fputs("\n\n", stderr);
		}
		for (auto& option : mandatory_options)
		{
			if (option && !isSet(*option))
			{
				cli_error = MissingOptions;
				fprintf(stderr, "Error: Missing mandatory option: %s", qPrintable(option->description()));
				fputs("\n\n", stderr);
			}
		}
		if (cli_error != NoError || isSet(help_option))
		{
			fputs(qPrintable(helpText()), stderr);
			return false;
		}
		return true;
	}
};



#ifdef QT_PRINTSUPPORT_LIB

bool exportViaPdf(const QString& output_path, Map& map, const QRectF& print_area, int dpi = 300)
{
	if (print_area.isEmpty())
	{
		fputs("Error: Map has no extent.\n", stderr);
		return false;
	}

	MapPrinter map_printer(map, nullptr);
	map_printer.setTarget(MapPrinter::pdfTarget());
	map_printer.setPrintArea(print_area);
	map_printer.setCustomPageSize(print_area.size());
	map_printer.setResolution(dpi);

	auto printer = map_printer.makePrinter();
	if (!printer)
	{
		fputs("Error: Failed to create PDF printer.\n", stderr);
		return false;
	}

	printer->setOutputFileName(output_path);

	// setOutputFileName may reset the page size, re-apply it
	printer->setFullPage(true);
	printer->setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Millimeter);
	printer->setPaperSize(map_printer.getPrintAreaPaperSize(), QPrinter::Millimeter);

	QPainter painter(printer.get());
	map_printer.drawPage(&painter, map_printer.getPrintArea());
	painter.end();
	return true;
}


bool exportViaImage(
    const QString& output_path,
    Map& map,
    const QRectF& print_area,
    int dpi,
    bool transparent_background,
    const char* image_format)
{
	if (print_area.isEmpty())
	{
		fputs("Error: Map has no extent.\n", stderr);
		return false;
	}

	MapPrinter map_printer(map, nullptr);
	map_printer.setTarget(MapPrinter::imageTarget());
	map_printer.setPrintArea(print_area);
	map_printer.setResolution(dpi);

	auto const& options = map_printer.getOptions();
	qreal const pixel_per_mm = options.resolution / 25.4;
	auto const mm_size = map_printer.getPrintAreaPaperSize();
	int const w = qMax(1, qRound(mm_size.width() * pixel_per_mm));
	int const h = qMax(1, qRound(mm_size.height() * pixel_per_mm));

	QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
	if (image.isNull())
	{
		fprintf(stderr, "Error: Not enough memory for an image of size %dx%d.\n", w, h);
		return false;
	}
	image.fill(transparent_background ? Qt::transparent : Qt::white);
	image.setDotsPerMeterX(qRound(pixel_per_mm * 1000));
	image.setDotsPerMeterY(qRound(pixel_per_mm * 1000));

	QPainter p(&image);
	map_printer.drawPage(&p, map_printer.getPrintArea(), &image);
	p.end();

	if (!image.save(output_path, image_format))
	{
		fprintf(stderr, "Error: Failed to save image to '%s'.\n", qPrintable(output_path));
		return false;
	}
	return true;
}


int doExport(MapperCommandLineParser& parser, const QStringList& args)
{
	QCommandLineOption input_option(
		QStringList{QLatin1String("i"), QLatin1String("input")},
		QLatin1String("Input map file."),
		QLatin1String("path"));
	parser.addOption(input_option);

	QCommandLineOption output_option(
		QStringList{QLatin1String("o"), QLatin1String("output")},
		QLatin1String("Output file path."),
		QLatin1String("path"));
	parser.addOption(output_option);

	QCommandLineOption format_option(
		QLatin1String("output-format"),
		QLatin1String("Output file format (e.g. pdf, png, jpg)."),
		QLatin1String("id"));
	parser.addOption(format_option);

	QCommandLineOption full_map_option(
	    QLatin1String("full-map"),
	    QLatin1String("Export the full map extent instead of the saved print area.")
	);
	parser.addOption(full_map_option);

	QCommandLineOption dpi_option(
		QLatin1String("dpi"),
		QLatin1String("Output resolution in DPI (default: 300)."),
		QLatin1String("dpi"),
		QLatin1String("300"));
	parser.addOption(dpi_option);
	
	QCommandLineOption transparent_option(
	    QLatin1String("transparent-background"),
	    QLatin1String("Use transparent background instead of white."));
	parser.addOption(transparent_option);
	
	parser.mandatory_options = { &input_option, &output_option };
	if (!parser.parseOrReport(args))
		return parser.cli_error;
	
	auto const input_path = parser.value(input_option);
	auto const output_path = parser.value(output_option);
	auto const format_id = parser.value(format_option);
	auto const transparent_background = parser.isSet(transparent_option);

	int const dpi = parser.value(dpi_option).toInt();
	if (dpi <= 1)
	{
		fputs("Error: dpi must be a positive integer.\n", stderr);
		return InvalidOption;
	}

	Map map;
	if (!map.loadFrom(input_path))
	{
		fprintf(stderr, "Error: Failed to load map from '%s'.\n", qPrintable(input_path));
		return OtherError;
	}

	auto const print_area = parser.isSet(full_map_option)
		? map.calculateExtent()
		: map.printerConfig().print_area;
	if (print_area.isEmpty())
	{
		fputs("Error: Map has no content in the selected print area.\n", stderr);
		return OtherError;
	}

	// Determine the format key: use format_id if set, otherwise the file extension
	auto const format_key = format_id.isEmpty() ? QFileInfo(output_path).suffix().toLower() : format_id.toLower();

	// Try MapPrinter for PDF and image formats (always, regardless of format_id)
	if (format_key == QLatin1String("pdf"))
	{
		if (exportViaPdf(output_path, map, print_area, dpi))
			return NoError;
		fputs("Error: PDF export failed.\n", stderr);
		return OtherError;
	}

	if (QImageWriter::supportedImageFormats().contains(format_key.toLatin1()))
	{
		// Pass explicit format when format_id is set, so QImage::save
		// uses the requested format regardless of file extension.
		QByteArray format_key_latin;
		const char* img_fmt = nullptr;
		if (!format_id.isEmpty())
		{
			format_key_latin = format_key.toLatin1();
			img_fmt = format_key_latin.constData();
		}
		if (exportViaImage(output_path, map, print_area, dpi, transparent_background, img_fmt))
			return NoError;
		fputs("Error: Image export failed.\n", stderr);
		return OtherError;
	}

	fprintf(stderr, "Error: No exporter found for '%s'.\n", qPrintable(output_path));
	return OtherError;
}

#endif


std::unique_ptr<Exporter> makeExporter(const QString& output_path, const Map& map, const QString& format_id)
{
	std::unique_ptr<Exporter> exporter;
	const FileFormat* format = format_id.isEmpty() ?
	                               FileFormats.findFormatForFilename(output_path, &FileFormat::supportsWriting) :
	                               FileFormats.findFormat(format_id.toLatin1().constData());
	if (format)
		exporter = format->makeExporter(output_path, &map, nullptr);
	return exporter;
}


int doSaveAs(MapperCommandLineParser& parser, const QStringList& args)
{
	QCommandLineOption input_option(
		QStringList{QLatin1String("i"), QLatin1String("input")},
		QLatin1String("Input map file."),
		QLatin1String("path"));
	parser.addOption(input_option);

	QCommandLineOption output_option(
		QStringList{QLatin1String("o"), QLatin1String("output")},
		QLatin1String("Output file path."),
		QLatin1String("path"));
	parser.addOption(output_option);

	QCommandLineOption format_option(
		QLatin1String("output-format"),
		QLatin1String("Output file format (cf. --list-file-formats)."),
		QLatin1String("id"),
		QString{});
	parser.addOption(format_option);
	
	QCommandLineOption quiet_option(
	    { QLatin1String("q"), QLatin1String("quiet") },
	    QLatin1String("Do not print warnings (unless failing)."));
	parser.addOption(quiet_option);
	
	parser.mandatory_options = { &input_option, &output_option };
	if (!parser.parseOrReport(args))
		return parser.cli_error;
	
	auto const input_path = parser.value(input_option);
	auto const output_path = parser.value(output_option);
	auto const format_id = parser.value(format_option);

	Map map;
	if (!map.loadFrom(input_path))
	{
		fprintf(stderr, "Error: Failed to load map from '%s'.\n", qPrintable(input_path));
		return OtherError;
	}
	
	auto exporter = makeExporter(output_path, map, format_id);
	if (!exporter)
	{
		fprintf(stderr, "Error: Failed to create %s exporter for '%s'.\n", qPrintable(format_id), qPrintable(output_path));
		return OtherError;
	}
	
	auto success = exporter->doExport();
	if (!success || !parser.isSet(quiet_option))
	{
		for (auto const& message : exporter->warnings())
			fputs(qPrintable(message), stderr);
	}
	
	if (!success)
	{
		fprintf(stderr, "Error: Failed to save map to '%s'.\n", qPrintable(output_path));
		return OtherError;
	}
	
	return NoError;
}


int doListFileFormats(MapperCommandLineParser& parser, const QStringList& args)
{
	if (!parser.parseOrReport(args))
		return parser.cli_error;

	fputs("The following file formats are available for writing:\n", stdout);
	fputs("\n1. Map and geospatial vector formats (--cli save-as):\n", stdout);
	for (auto const* format : FileFormats.formats()) {
		if (format->supportsWriting())
			fprintf(stdout, "   %-26s %s\n", format->id(), qPrintable(format->description()));
	}
	fputs("\n2. Document and image formats (--cli export):\n", stdout);
#ifdef QT_PRINTSUPPORT_LIB
	fprintf(stdout, "   %-26s %s\n", "pdf", "application/pdf");
#endif
	for (auto const& mimetype : QImageWriter::supportedMimeTypes())
	{
		auto formats = QImageWriter::imageFormatsForMimeType(mimetype);
		if (!formats.empty())
			fprintf(stdout, "   %-26s %s\n", formats[0].constData(), mimetype.constData());
	}
	return NoError;
}


struct SubCommand {
	const char* name;
	const char* description;
	int (*handler)(MapperCommandLineParser&, const QStringList&);
};

const SubCommand sub_commands[] = {
#ifdef QT_PRINTSUPPORT_LIB
	{ "export",        "Export map to PDF and image formats.",      doExport },
#endif
	{ "save-as",       "Save to map or geospatial vector format.",  doSaveAs },
	{ "list-file-formats", "List all available file formats.",      doListFileFormats },
};

}  // namespace



bool isRequested(int argc, char** argv)
{
	for (int i = 1; i < argc; ++i)
	{
		// catch variations of --cli and --help, incl. --help-all
		if (qstrncmp(argv[i], "--cli", 5) == 0 ||
		    qstrncmp(argv[i], "--help", 6) == 0 ||
		    qstrcmp(argv[i], "-h") == 0 ||
		    qstrcmp(argv[i], "-?") == 0)
			return true;
	}
	return false;
}

int main(int argc, char** argv)
{
	// A QGuiApplication is needed for QFont, i.e. pdf/image export, and
	// "WIN32" executables may need to use message boxes instead of stdout.
	// On Linux, the cli may does not need any GUI display server.
	// Default to offscreen rendering when no platform is explicitly set.
#if defined(Q_OS_LINUX)
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
	
	QGuiApplication cli_app(argc, argv);
	auto args = QCoreApplication::arguments();  // QGuiApplication args removed
	
	QCommandLineOption cli_option { QLatin1String("cli"), {}, QLatin1String("command") };
	cli_option.setFlags(QCommandLineOption::HiddenFromHelp);
	
	MapperCommandLineParser parser;
	parser.help_option = parser.addHelpOption();
	parser.addOption(cli_option);
	parser.parse(args.mid(0, 3));  // <executable> --cli <command>
	
	auto const show_help_all_option = QString::fromLatin1("--help-all");
	auto const show_help_all = args.contains(show_help_all_option);
	auto const command = show_help_all ? QString{} : parser.value(cli_option);
	for (const auto& cmd : sub_commands)
	{
		if (command == QLatin1String(cmd.name))
		{
			// Prepare specific parser and help
			parser.setApplicationDescription(QString::asprintf("\n--cli %s   %s", cmd.name, cmd.description));
			return cmd.handler(parser, args);
		}
	}
	
	// Prepare generic help
	for (const auto& cmd : sub_commands)
	{
		parser.addOption({
		    QString::asprintf("cli %s", cmd.name),
			QLatin1String(cmd.description)
		});
	}
	
	// Reaching the text for --help-all only via QCommandLineParser::parse()
	if (show_help_all)
	{
		parser.process({args[0], show_help_all_option});
		return NoError;
	}
	
	auto exit_code = NoCommand;
	if (!command.isEmpty())
	{
		fprintf(stderr, "Error: Unknown cli command '%s'\n\n", qPrintable(command));
		exit_code = InvalidOption;
	}
	fputs(qPrintable(parser.helpText()), stderr);
	return exit_code;
}


}  // namespace cli

}  // namespace OpenOrienteering
