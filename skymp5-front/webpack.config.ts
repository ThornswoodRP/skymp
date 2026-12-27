const path = require("path");
const fs = require("fs");
const webpack = require("webpack");
const config = require("./config");

const distPath = path.isAbsolute(config.outputPath)
  ? config.outputPath
  : path.resolve(__dirname, config.outputPath);

const PAGE_STYLES = path.resolve(__dirname, "src/main.scss");

// Writes public/index.html, the page that loads build.js, beside build.js as
// index.html. The page names build.js itself, so it is written as it is
// (Thornswood #5015: html-webpack-plugin did this and brought packages with
// open advisories that no release of it has moved off).
class EmitPage {
  file: string;

  constructor(file: string) {
    this.file = file;
  }

  apply(compiler: any) {
    compiler.hooks.thisCompilation.tap("EmitPage", (compilation: any) => {
      compilation.fileDependencies.add(this.file);
      compilation.hooks.processAssets.tap(
        { name: "EmitPage", stage: webpack.Compilation.PROCESS_ASSETS_STAGE_ADDITIONAL },
        () => {
          compilation.emitAsset("index.html", new webpack.sources.RawSource(fs.readFileSync(this.file)));
        }
      );
    });
  }
}

module.exports = {
  entry: path.resolve(__dirname, "src/index.js"),
  output: {
    path: distPath,
    filename: "build.js",
  },
  mode: "development",
  devServer: {
    port: 1234,
    hot: true,
  },
  plugins: [new EmitPage(path.resolve(__dirname, "public/index.html"))],
  module: {
    rules: [
      {
        test: /\.(js|jsx)$/,
        exclude: /node_modules/,
        use: ['babel-loader'],
      },
      { test: /\.tsx?$/, loader: 'ts-loader' },
      {
        test: /\.m?js$/,
        exclude: /(node_modules|bower_components|bridge)/,
        use: {
          loader: "babel-loader",
        },
      },
      {
        // The page itself: html, body and the reset over everything on it.
        test: /\.s[ac]ss/i,
        include: PAGE_STYLES,
        use: ["style-loader", "css-loader", "sass-loader"],
      },
      {
        // Everything else styles this interface alone, see scope-to-root.js.
        test: /\.s[ac]ss/i,
        exclude: PAGE_STYLES,
        use: ["style-loader", "css-loader", path.resolve(__dirname, "scope-to-root.js"), "sass-loader"],
      },
      {
        test: /\.css/i,
        use: ["style-loader", "css-loader"],
      },
      {
        test: /\.(png|svg|jpg|gif|mp3|wav)$/,
        use: "file-loader",
      },
    ],
  },
  resolve: {
    extensions: ['*', '.js', '.jsx', '.ts', '.tsx'],
  },
};
