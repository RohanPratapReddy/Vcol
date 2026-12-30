# Functions of formulas

Every function of sheets, `vcol blocks` and `CALC`.

> **Status:** draft for version 0.0.0. This list was made from the catalogue that the program prints with `vcol blocks`. Not every function was tried for this page.

1214 functions in 25 groups. An argument in brackets can be left out; `..` can be repeated. Many carry the names that people know from spreadsheets. They are written from public descriptions and are not those programs; results can differ in rare cases.

- Formulas begin with `=` and are used in sheets, in the steps of [datasets](../../formats/dvcol.md), and in `CALC` inside a [`.qvcol`](../../formats/qvcol.md).
- Operators: `+` `-` `*` `/` `^` `%` `&` `=` `<>` `<` `>` `<=` `>=`
- In SQL there is [another set](functions.md).

| Group | Functions |
|---|---|
| [Tensor](#tensor) | 186 |
| [Statistics](#statistics) | 148 |
| [Media](#media) | 105 |
| [Vision](#vision) | 85 |
| [Math](#math) | 76 |
| [Matrix](#matrix) | 72 |
| [Sound](#sound) | 66 |
| [Finance](#finance) | 55 |
| [Engineering](#engineering) | 55 |
| [Text](#text) | 50 |
| [Neural network](#neural-network) | 36 |
| [List](#list) | 35 |
| [Signal](#signal) | 32 |
| [Date](#date) | 27 |
| [Lookup](#lookup) | 23 |
| [Record](#record) | 22 |
| [Graph](#graph) | 21 |
| [Film](#film) | 19 |
| [Tree](#tree) | 18 |
| [Logic](#logic) | 15 |
| [Loss](#loss) | 15 |
| [Information](#information) | 14 |
| [Curve](#curve) | 14 |
| [Complex](#complex) | 13 |
| [Machine](#machine) | 12 |

## Tensor

| Function | Gives | |
|---|---|---|
| `TENSOR.ZEROS(size ..)` | object | all zeros |
| `TENSOR.ONES(size ..)` | object | all ones |
| `TENSOR.SHAPE(list)` | object | its sizes |
| `TENSOR.NDIM(list)` | number | how many sizes it has |
| `TENSOR.SIZE(list)` | number | how many numbers |
| `TENSOR.RESHAPE(list, sizes)` | object | the same numbers with other sizes |
| `TENSOR.TRANSPOSE(list, [order])` | object | its sizes in another order |
| `TENSOR.FLATTEN(list)` | object | one row of numbers |
| `TENSOR.SLICE(list, from, to, [step])` | object | a part |
| `TENSOR.CONCAT(list ..)` | object | one behind the other |
| `TENSOR.GET(list, place ..)` | any | one number or part, from 0 |
| `TENSOR.ADD(a, b)` | object | adds number by number |
| `TENSOR.SUB(a, b)` | object | subtracts |
| `TENSOR.MUL(a, b)` | object | multiplies number by number |
| `TENSOR.DIV(a, b)` | object | divides |
| `TENSOR.POW(a, b)` | object | powers |
| `TENSOR.LEAST(a, b)` | object | the smaller ones |
| `TENSOR.MOST(a, b)` | object | the larger ones |
| `TENSOR.SUM(list, [axis])` | any | adds up |
| `TENSOR.MEAN(list, [axis])` | any | the mean |
| `TENSOR.MAX(list, [axis])` | any | the largest |
| `TENSOR.MIN(list, [axis])` | any | the smallest |
| `TENSOR.PROD(list, [axis])` | any | multiplies |
| `TENSOR.ARGMAX(list, [axis])` | any | where the largest stands |
| `TENSOR.ARGMIN(list, [axis])` | any | where the smallest stands |
| `TENSOR.SOFTMAX(list, [axis])` | object | as parts that add up to 1 |
| `TENSOR.CUMSUM(list, [axis])` | object | running sums |
| `TENSOR.ABS(list)` | object | without their sign |
| `TENSOR.NEG(list)` | object | with the other sign |
| `TENSOR.SIGN(list)` | object | -1, 0 or 1 |
| `TENSOR.EXP(list)` | object | e to each |
| `TENSOR.EXP2(list)` | object | 2 to each |
| `TENSOR.EXPM1(list)` | object | e to each, less 1, exact near 0 |
| `TENSOR.LOG(list)` | object | natural logarithms |
| `TENSOR.LOG1P(list)` | object | logarithms of 1 + each, exact near 0 |
| `TENSOR.LOG2(list)` | object | logarithms to the base 2 |
| `TENSOR.LOG10(list)` | object | logarithms to the base 10 |
| `TENSOR.SQRT(list)` | object | square roots |
| `TENSOR.RSQRT(list)` | object | 1 / square roots |
| `TENSOR.CBRT(list)` | object | cube roots |
| `TENSOR.SQUARE(list)` | object | squares |
| `TENSOR.RECIPROCAL(list)` | object | 1 / each |
| `TENSOR.SIN(list)` | object | sines |
| `TENSOR.COS(list)` | object | cosines |
| `TENSOR.TAN(list)` | object | tangents |
| `TENSOR.ASIN(list)` | object | arc sines |
| `TENSOR.ACOS(list)` | object | arc cosines |
| `TENSOR.ATAN(list)` | object | arc tangents |
| `TENSOR.SINH(list)` | object | hyperbolic sines |
| `TENSOR.COSH(list)` | object | hyperbolic cosines |
| `TENSOR.TANH(list)` | object | hyperbolic tangents |
| `TENSOR.ASINH(list)` | object | inverse hyperbolic sines |
| `TENSOR.ACOSH(list)` | object | inverse hyperbolic cosines |
| `TENSOR.ATANH(list)` | object | inverse hyperbolic tangents |
| `TENSOR.FLOOR(list)` | object | down to whole numbers |
| `TENSOR.CEIL(list)` | object | up to whole numbers |
| `TENSOR.ROUND(list, [digits])` | object | to so many digits, a half to the even neighbour |
| `TENSOR.TRUNC(list)` | object | without what is behind the point |
| `TENSOR.FRAC(list)` | object | only what is behind the point |
| `TENSOR.RADIANS(list)` | object | degrees as radians |
| `TENSOR.DEGREES(list)` | object | radians as degrees |
| `TENSOR.NOT(list)` | object | 1 where there is a 0 |
| `TENSOR.ISNULL(list)` | object | 1 where there is a gap |
| `TENSOR.FILL(list, [value])` | object | a value for the gaps |
| `TENSOR.CLIP(list, [least], [most])` | object | not below and not above these |
| `TENSOR.ERF(list)` | object | the error function |
| `TENSOR.ERFC(list)` | object | 1 less the error function |
| `TENSOR.ERFCX(list)` | object | erfc without its fall: e^(x^2) erfc(x) |
| `TENSOR.ERFINV(list)` | object | the inverse of the error function |
| `TENSOR.GAMMA(list)` | object | the gamma function |
| `TENSOR.LGAMMA(list)` | object | logarithms of the gamma function |
| `TENSOR.DIGAMMA(list)` | object | slopes of these logarithms |
| `TENSOR.SINC(list)` | object | sin(pi x) / (pi x) |
| `TENSOR.ENTR(list)` | object | -x ln x, for entropies |
| `TENSOR.LOGIT(list)` | object | ln(p / (1 - p)) |
| `TENSOR.NDTR(list)` | object | parts of the normal distribution below |
| `TENSOR.NDTRI(list)` | object | where such parts of the normal distribution end |
| `TENSOR.LOG_NDTR(list)` | object | logarithms of these parts, exact far out |
| `TENSOR.I0(list)` | object | modified Bessel function of order 0 |
| `TENSOR.I1(list)` | object | modified Bessel function of order 1 |
| `TENSOR.I0E(list)` | object | the same of order 0, times e^-abs(x) |
| `TENSOR.I1E(list)` | object | the same of order 1, times e^-abs(x) |
| `TENSOR.J0(list)` | object | Bessel function of order 0 |
| `TENSOR.J1(list)` | object | Bessel function of order 1 |
| `TENSOR.Y0(list)` | object | Bessel function of the second kind, order 0 |
| `TENSOR.Y1(list)` | object | Bessel function of the second kind, order 1 |
| `TENSOR.K0(list)` | object | modified Bessel function of the second kind, order 0 |
| `TENSOR.K1(list)` | object | modified Bessel function of the second kind, order 1 |
| `TENSOR.ATAN2(y, x)` | object | angles of points |
| `TENSOR.HYPOT(a, b)` | object | lengths of the long side |
| `TENSOR.MOD(a, b)` | object | remainders with the sign of the divisor |
| `TENSOR.FMOD(a, b)` | object | remainders with the sign of the number |
| `TENSOR.FLOORDIV(a, b)` | object | divides, down to whole numbers |
| `TENSOR.COPYSIGN(a, b)` | object | the numbers of a with the signs of b |
| `TENSOR.LOGADDEXP(a, b)` | object | ln(e^a + e^b) |
| `TENSOR.XLOGY(a, b)` | object | a ln b, and 0 where a is 0 |
| `TENSOR.XLOG1PY(a, b)` | object | a ln(1 + b), and 0 where a is 0 |
| `TENSOR.REL_ENTR(a, b)` | object | a ln(a / b) |
| `TENSOR.SQUARED_DIFFERENCE(a, b)` | object | (a - b)^2 |
| `TENSOR.DIVIDE_NO_NAN(a, b)` | object | divides, and gives 0 where b is 0 |
| `TENSOR.HEAVISIDE(list, middle)` | object | 0 below 0, 1 above, this at 0 |
| `TENSOR.EQ(a, b)` | object | 1 where they are equal |
| `TENSOR.NE(a, b)` | object | 1 where they are different |
| `TENSOR.LT(a, b)` | object | 1 where a is below b |
| `TENSOR.LE(a, b)` | object | 1 where a is not above b |
| `TENSOR.GT(a, b)` | object | 1 where a is above b |
| `TENSOR.GE(a, b)` | object | 1 where a is not below b |
| `TENSOR.AND(a, b)` | object | 1 where neither is 0 |
| `TENSOR.OR(a, b)` | object | 1 where one is not 0 |
| `TENSOR.XOR(a, b)` | object | 1 where exactly one is not 0 |
| `TENSOR.GCD(a, b)` | object | greatest common divisors |
| `TENSOR.LCM(a, b)` | object | least common multiples |
| `TENSOR.ISCLOSE(a, b, [relative], [absolute])` | object | 1 where they are nearly equal |
| `TENSOR.GAMMAINC(a, x)` | object | the lower part of the gamma function |
| `TENSOR.GAMMAINCC(a, x)` | object | the upper part of the gamma function |
| `TENSOR.BETALN(a, b)` | object | logarithms of the beta function |
| `TENSOR.POLYGAMMA(order, x)` | object | further slopes of the gamma function |
| `TENSOR.ZETA(s, q)` | object | the zeta function; q = 1 is that of Riemann |
| `TENSOR.WHERE(condition, a, b)` | object | a where the condition is not 0, else b |
| `TENSOR.LERP(a, b, weight)` | object | from a towards b |
| `TENSOR.STD(list, [axis], [ddof], [keep])` | any | the standard deviation; ddof 1: of a sample |
| `TENSOR.VAR(list, [axis], [ddof], [keep])` | any | the variance; ddof 1: of a sample |
| `TENSOR.MEDIAN(list, [axis], [keep])` | any | the middle value |
| `TENSOR.QUANTILE(list, [axis], [part], [keep])` | any | below which such a part lies |
| `TENSOR.LOGSUMEXP(list, [axis], [keep])` | any | the logarithm of the sum of e to each |
| `TENSOR.NORM(list, [axis], [kind], [keep])` | any | the length: 2 the usual one, 1 the sum without signs |
| `TENSOR.ANY(list, [axis], [keep])` | any | 1 when one is not 0 |
| `TENSOR.ALL(list, [axis], [keep])` | any | 1 when none is 0 |
| `TENSOR.COUNT_NONZERO(list, [axis], [keep])` | any | how many are not 0 |
| `TENSOR.PTP(list, [axis], [keep])` | any | the largest less the smallest |
| `TENSOR.SKEW(list, [axis], [keep])` | any | how much it leans to one side |
| `TENSOR.KURTOSIS(list, [axis], [keep])` | any | how heavy the ends are; 0: as the normal distribution |
| `TENSOR.NANSUM(list, [axis], [keep])` | any | the sum without gaps |
| `TENSOR.NANMEAN(list, [axis], [keep])` | any | the mean without gaps |
| `TENSOR.NANMIN(list, [axis], [keep])` | any | the smallest without gaps |
| `TENSOR.NANMAX(list, [axis], [keep])` | any | the largest without gaps |
| `TENSOR.NANSTD(list, [axis], [ddof], [keep])` | any | the standard deviation without gaps |
| `TENSOR.NANMEDIAN(list, [axis], [keep])` | any | the middle value without gaps |
| `TENSOR.CUMPROD(list, [axis])` | object | running products |
| `TENSOR.CUMMAX(list, [axis])` | object | the largest so far |
| `TENSOR.CUMMIN(list, [axis])` | object | the smallest so far |
| `TENSOR.LOGCUMSUMEXP(list, [axis])` | object | running logarithms of sums of e to each |
| `TENSOR.LOG_SOFTMAX(list, [axis])` | object | logarithms of SOFTMAX |
| `TENSOR.SOFTMIN(list, [axis])` | object | as parts that add up to 1, the smallest is most |
| `TENSOR.NORMALIZE(list, [axis], [kind])` | object | every line brought to length 1 |
| `TENSOR.ZSCORE(list, [axis], [ddof])` | object | how many standard deviations from the mean |
| `TENSOR.MINMAX(list, [axis], [least], [most])` | object | every line brought between two numbers |
| `TENSOR.FLIP(list, [axis])` | object | the other way round |
| `TENSOR.DIFF(list, [axis], [times])` | object | differences of neighbours |
| `TENSOR.SORT(list, [axis], [down])` | object | in order |
| `TENSOR.ARGSORT(list, [axis], [down])` | object | the places in order |
| `TENSOR.TOPK(list, count, [axis], [smallest])` | object | the largest ones and their places |
| `TENSOR.UNIQUE(list)` | object | different numbers, where each belongs, how often |
| `TENSOR.SEARCHSORTED(sorted, list, [right])` | object | where they would stand |
| `TENSOR.BINCOUNT(list, [weights], [least])` | object | how often 0, 1, 2 .. are there |
| `TENSOR.HISTOGRAM(list, [classes], [from], [to])` | object | how many lie in each class |
| `TENSOR.NONZERO(list)` | object | the places of all that are not 0 |
| `TENSOR.ISIN(list, of)` | object | 1 where a number is one of these |
| `TENSOR.SELECT(list, mask)` | object | those where the mask is not 0 |
| `TENSOR.AVERAGE(list, weights, [axis])` | any | the mean with weights |
| `TENSOR.STACK(list ..)` | object | as a new dimension; a number at the end says which |
| `TENSOR.TILE(list, times ..)` | object | laid side by side so often |
| `TENSOR.REPEAT(list, times, [axis])` | object | each one so often |
| `TENSOR.ROLL(list, by, [axis])` | object | moved on, and in again at the other end |
| `TENSOR.PAD(list, count, [way], [value])` | object | wider at the ends: constant, edge, reflect, symmetric, wrap |
| `TENSOR.SQUEEZE(list, [axis])` | object | without sizes of 1 |
| `TENSOR.EXPAND(list, [axis])` | object | with one more size of 1 |
| `TENSOR.BROADCAST(list, size ..)` | object | repeated up to these sizes |
| `TENSOR.TAKE(list, places, [axis])` | object | whole parts by their places |
| `TENSOR.GATHER(list, places, [axis])` | object | another place for each along a dimension |
| `TENSOR.SEGMENT(list, groups, [way], [count])` | object | sum, mean, max, min or prod of every group |
| `TENSOR.ONE_HOT(classes, [count])` | object | a 1 at the place of each class |
| `TENSOR.TRIL(matrix, [diagonal])` | object | 0 above the diagonal |
| `TENSOR.TRIU(matrix, [diagonal])` | object | 0 below the diagonal |
| `TENSOR.FRAME(list, size, [step])` | object | parts that move along |
| `TENSOR.SPLIT(list, parts, [axis])` | object | cut into parts |
| `TENSOR.LINSPACE(from, to, [count])` | object | numbers with the same distance |
| `TENSOR.LOGSPACE(from, to, [count], [base])` | object | powers with the same factor |
| `TENSOR.FULL(value, size ..)` | object | one number everywhere |
| `TENSOR.RANDOM(start, size ..)` | object | numbers by chance from 0 to 1; the same for the same start |
| `TENSOR.RANDOM_NORMAL(start, size ..)` | object | normally distributed numbers by chance |
| `TENSOR.PERMUTATION(start, count)` | object | 0, 1, 2 .. in any order |
| `TENSOR.MESHGRID(list ..)` | object | all combinations of the lists |
| `TENSOR.EINSUM(rule, list ..)` | object | products and sums by letters: ij,jk->ik |
| `TENSOR.DOT(a, b, [dimensions])` | object | sums over the last dimensions of a and the first of b |
| `TENSOR.MATMUL(a, b)` | object | matrix products side by side |

## Statistics

| Function | Gives | |
|---|---|---|
| `AVERAGE(numbers)` | number | the mean |
| `AVERAGEA(values)` | number | the mean, where texts count as 0 |
| `AVERAGEIF(column, condition, [numbers])` | number | the mean where a condition holds |
| `AVERAGEIFS(numbers, column, condition ..)` | number | the mean where all conditions hold |
| `COUNT(values ..)` | number | how many numbers |
| `COUNTA(values ..)` | number | how many are not blank |
| `COUNTBLANK(column)` | number | how many are blank |
| `COUNTIF(column, condition)` | number | how many meet a condition |
| `COUNTIFS(column, condition ..)` | number | how many meet all conditions |
| `COUNTUNIQUE(column)` | number | how many different values |
| `MIN(numbers ..)` | any | the smallest |
| `MAX(numbers ..)` | any | the largest |
| `MINA(values)` | number | the smallest, where texts count as 0 |
| `MAXA(values)` | number | the largest, where texts count as 0 |
| `MINIFS(numbers, column, condition ..)` | any | the smallest where all conditions hold |
| `MAXIFS(numbers, column, condition ..)` | any | the largest where all conditions hold |
| `MEDIAN(numbers)` | number | the one in the middle |
| `MODE(numbers)` | number | the most frequent number |
| `MODE.SNGL(numbers)` | number | the most frequent number |
| `LARGE(numbers, k)` | number | the k-th largest |
| `SMALL(numbers, k)` | number | the k-th smallest |
| `STDEV(numbers)` | number | the standard deviation of a sample |
| `STDEV.S(numbers)` | number | the standard deviation of a sample |
| `STDEV.P(numbers)` | number | the standard deviation of all |
| `STDEVP(numbers)` | number | the standard deviation of all |
| `STDEVA(values)` | number | the same, where texts count as 0 |
| `STDEVPA(values)` | number | the same, where texts count as 0 |
| `VAR(numbers)` | number | the variance of a sample |
| `VAR.S(numbers)` | number | the variance of a sample |
| `VAR.P(numbers)` | number | the variance of all |
| `VARP(numbers)` | number | the variance of all |
| `VARA(values)` | number | the same, where texts count as 0 |
| `VARPA(values)` | number | the same, where texts count as 0 |
| `AVEDEV(numbers)` | number | the mean distance to the mean |
| `DEVSQ(numbers)` | number | the sum of the squared distances to the mean |
| `GEOMEAN(numbers)` | number | the geometric mean |
| `HARMEAN(numbers)` | number | the harmonic mean |
| `SKEW(numbers)` | number | how lopsided |
| `SKEW.P(numbers)` | number | how lopsided, of all |
| `KURT(numbers)` | number | how heavy the ends are |
| `TRIMMEAN(numbers, part)` | number | the mean without a part at both ends |
| `PERCENTILE(numbers, k)` | number | the value below which a part k lies |
| `PERCENTILE.INC(numbers, k)` | number | the value below which a part k lies, 0 and 1 included |
| `PERCENTILE.EXC(numbers, k)` | number | the same without 0 and 1 |
| `QUARTILE(numbers, quarter)` | number | the ends of the quarters, 0 to 4 |
| `QUARTILE.INC(numbers, quarter)` | number | the ends of the quarters, 0 to 4 |
| `QUARTILE.EXC(numbers, quarter)` | number | the ends of the quarters, 1 to 3 |
| `PERCENTRANK(numbers, x, [digits])` | number | which part lies below x |
| `PERCENTRANK.INC(numbers, x, [digits])` | number | which part lies below x |
| `PERCENTRANK.EXC(numbers, x, [digits])` | number | which part lies below x, without 0 and 1 |
| `RANK(number, numbers, [order])` | number | the place among the others; order 1: the smallest is first |
| `RANK.EQ(number, numbers, [order])` | number | the place among the others; order 1: the smallest is first |
| `RANK.AVG(number, numbers, [order])` | number | the place; equal ones share the mean of their places |
| `CORREL(x, y)` | number | how closely two columns go together |
| `PEARSON(x, y)` | number | the same as CORREL |
| `RSQ(ys, xs)` | number | the square of CORREL |
| `COVAR(x, y)` | number | the covariance of all |
| `COVARIANCE.P(x, y)` | number | the covariance of all |
| `COVARIANCE.S(x, y)` | number | the covariance of a sample |
| `SLOPE(ys, xs)` | number | the slope of the straight line through the points |
| `INTERCEPT(ys, xs)` | number | where that line is at x = 0 |
| `STEYX(ys, xs)` | number | the error of that line |
| `FORECAST(x, ys, xs)` | number | the value of the straight line at x |
| `FORECAST.LINEAR(x, ys, xs)` | number | the value of the straight line at x |
| `TREND(ys, [xs], [x], [line])` | number | the value of the straight line at x, or at every known x; line FALSE: through 0 |
| `GROWTH(ys, [xs], [x], [line])` | number | the value of the exponential curve at x, or at every known x |
| `LINEST(ys, [xs], [line], [more])` | list | the line through points: its factors, the last variable first, and where it starts; more: with errors, R squared, F |
| `LOGEST(ys, [xs], [line], [more])` | list | the same for a curve y = b * m ^ x |
| `FORECAST.ETS(time, values, times, [season], [fill], [together])` | number | what comes next in a series with a trend and seasons; season 1: found out, 0: none |
| `FORECAST.ETS.CONFINT(time, values, times, [confidence], [season], [fill], [together])` | number | how far the forecast may be off |
| `FORECAST.ETS.SEASONALITY(values, times, [fill], [together])` | number | after how many steps a series repeats, 1 when it does not |
| `FORECAST.ETS.STAT(values, times, number, [season], [fill], [together])` | number | 1, 2, 3 the factors of level, trend and season, 4 MASE, 5 SMAPE, 6 MAE, 7 RMSE, 8 the step |
| `PROB(values, chances, low, [high])` | number | the chance of a value from low to high |
| `T.TEST(a, b, tails, type)` | number | the chance that two samples have one mean |
| `TTEST(a, b, tails, type)` | number | the same as T.TEST |
| `F.TEST(a, b)` | number | the chance that two samples have one variance |
| `FTEST(a, b)` | number | the same as F.TEST |
| `CHISQ.TEST(actual, expected)` | number | the chance of such a difference |
| `CHITEST(actual, expected)` | number | the same as CHISQ.TEST |
| `Z.TEST(numbers, x, [sigma])` | number | the chance of a mean above x |
| `ZTEST(numbers, x, [sigma])` | number | the same as Z.TEST |
| `PERMUT(number, chosen)` | number | ordered ways to choose |
| `PERMUTATIONA(number, chosen)` | number | the same when each may be taken again |
| `STANDARDIZE(x, mean, deviation)` | number | the distance to the mean in deviations |
| `FISHER(x)` | number | the Fisher transformation |
| `FISHERINV(y)` | number | its inverse |
| `GAUSS(z)` | number | the chance to lie from the mean to z |
| `PHI(x)` | number | the density of the standard normal distribution |
| `GAMMA(x)` | number | the gamma function |
| `GAMMALN(x)` | number | its logarithm |
| `GAMMALN.PRECISE(x)` | number | its logarithm |
| `NORM.DIST(x, mean, deviation, cumulative)` | number | the normal distribution |
| `NORMDIST(x, mean, deviation, cumulative)` | number | the normal distribution |
| `NORM.INV(chance, mean, deviation)` | number | its inverse |
| `NORMINV(chance, mean, deviation)` | number | its inverse |
| `NORM.S.DIST(z, cumulative)` | number | the standard normal distribution |
| `NORMSDIST(z)` | number | the standard normal distribution |
| `NORM.S.INV(chance)` | number | its inverse |
| `NORMSINV(chance)` | number | its inverse |
| `LOGNORM.DIST(x, mean, deviation, cumulative)` | number | the lognormal distribution |
| `LOGNORMDIST(x, mean, deviation)` | number | the lognormal distribution |
| `LOGNORM.INV(chance, mean, deviation)` | number | its inverse |
| `LOGINV(chance, mean, deviation)` | number | its inverse |
| `EXPON.DIST(x, lambda, cumulative)` | number | the exponential distribution |
| `EXPONDIST(x, lambda, cumulative)` | number | the exponential distribution |
| `WEIBULL.DIST(x, alpha, beta, cumulative)` | number | the Weibull distribution |
| `WEIBULL(x, alpha, beta, cumulative)` | number | the Weibull distribution |
| `GAMMA.DIST(x, alpha, beta, cumulative)` | number | the gamma distribution |
| `GAMMADIST(x, alpha, beta, cumulative)` | number | the gamma distribution |
| `GAMMA.INV(chance, alpha, beta)` | number | its inverse |
| `GAMMAINV(chance, alpha, beta)` | number | its inverse |
| `BETA.DIST(x, alpha, beta, cumulative, [low], [high])` | number | the beta distribution |
| `BETADIST(x, alpha, beta, [low], [high])` | number | the beta distribution |
| `BETA.INV(chance, alpha, beta, [low], [high])` | number | its inverse |
| `BETAINV(chance, alpha, beta, [low], [high])` | number | its inverse |
| `CHISQ.DIST(x, freedom, cumulative)` | number | the chi-squared distribution |
| `CHISQ.DIST.RT(x, freedom)` | number | its right end |
| `CHIDIST(x, freedom)` | number | its right end |
| `CHISQ.INV(chance, freedom)` | number | its inverse |
| `CHISQ.INV.RT(chance, freedom)` | number | the inverse of the right end |
| `CHIINV(chance, freedom)` | number | the inverse of the right end |
| `F.DIST(x, freedom1, freedom2, cumulative)` | number | the F distribution |
| `F.DIST.RT(x, freedom1, freedom2)` | number | its right end |
| `FDIST(x, freedom1, freedom2)` | number | its right end |
| `F.INV(chance, freedom1, freedom2)` | number | its inverse |
| `F.INV.RT(chance, freedom1, freedom2)` | number | the inverse of the right end |
| `FINV(chance, freedom1, freedom2)` | number | the inverse of the right end |
| `T.DIST(x, freedom, cumulative)` | number | the t distribution of Student |
| `T.DIST.RT(x, freedom)` | number | its right end |
| `T.DIST.2T(x, freedom)` | number | both its ends |
| `TDIST(x, freedom, tails)` | number | one end or both |
| `T.INV(chance, freedom)` | number | its inverse |
| `T.INV.2T(chance, freedom)` | number | the inverse of both ends |
| `TINV(chance, freedom)` | number | the inverse of both ends |
| `BINOM.DIST(hits, trials, chance, cumulative)` | number | the binomial distribution |
| `BINOMDIST(hits, trials, chance, cumulative)` | number | the binomial distribution |
| `BINOM.DIST.RANGE(trials, chance, from, [to])` | number | the chance of so many hits |
| `BINOM.INV(trials, chance, alpha)` | number | its inverse |
| `CRITBINOM(trials, chance, alpha)` | number | its inverse |
| `NEGBINOM.DIST(misses, hits, chance, cumulative)` | number | misses before so many hits |
| `NEGBINOMDIST(misses, hits, chance)` | number | misses before so many hits |
| `HYPGEOM.DIST(hits, drawn, marked, all, cumulative)` | number | drawing without putting back |
| `HYPGEOMDIST(hits, drawn, marked, all)` | number | drawing without putting back |
| `POISSON.DIST(x, mean, cumulative)` | number | the Poisson distribution |
| `POISSON(x, mean, cumulative)` | number | the Poisson distribution |
| `CONFIDENCE.NORM(alpha, deviation, size)` | number | how far the mean may be off |
| `CONFIDENCE(alpha, deviation, size)` | number | how far the mean may be off |
| `CONFIDENCE.T(alpha, deviation, size)` | number | the same with the t distribution |

## Media

| Function | Gives | |
|---|---|---|
| `MEDIA.INFO(file)` | object | what kind of picture, sound or film it is |
| `MEDIA.FORMAT(file)` | text | png, jpeg, wav .. |
| `MEDIA.CONVERT(file, format, [bits])` | object | as png, jpg, gif, webp, tiff, bmp, ppm, qoi, tga, avi, wav, flac, aiff or au |
| `MEDIA.TO_TENSOR(file, [scaled])` | object | its numbers |
| `IMAGE.WIDTH(image)` | number | in points |
| `IMAGE.HEIGHT(image)` | number | in points |
| `IMAGE.CHANNELS(image)` | number | 1 grey, 3 colours, 4 with transparency |
| `IMAGE.RESIZE(image, width, height, [method])` | object | nearest, bilinear, bicubic, lanczos3 or area |
| `IMAGE.SCALE(image, factor, [method])` | object | larger or smaller |
| `IMAGE.CROP(image, left, top, width, height)` | object | a part |
| `IMAGE.PAD(image, left, top, right, bottom, [mode], [value])` | object | a border |
| `IMAGE.ROTATE(image, degrees, [whole], [fill])` | object | against the clock |
| `IMAGE.FLIP(image, way)` | object | h or v |
| `IMAGE.WARP(image, matrix, [width], [height])` | object | through a 3 x 3 matrix |
| `IMAGE.GRAYSCALE(image)` | object | without colours |
| `IMAGE.HASH(image)` | text | a short mark: pictures that look alike have similar ones |
| `IMAGE.HASH_DISTANCE(a, b)` | number | 0 to 64 |
| `IMAGE.PSNR(a, b)` | number | how close two pictures are, in decibel |
| `IMAGE.SSIM(a, b)` | number | how alike two pictures look, up to 1 |
| `IMAGE.MSE(a, b)` | number | the mean squared difference |
| `FILTER.BOX_BLUR(image, radius)` | object | blurs |
| `FILTER.GAUSSIAN_BLUR(image, sigma, [radius])` | object | blurs softly |
| `FILTER.MEDIAN(image, size)` | object | takes specks out |
| `FILTER.BILATERAL(image, size, colour, space)` | object | blurs but keeps edges |
| `FILTER.MOTION_BLUR(image, length, angle)` | object | as if moved |
| `FILTER.RADIAL_BLUR(image, x, y, strength)` | object | blurs around a point |
| `FILTER.SHARPEN(image, [strength])` | object | sharper |
| `FILTER.UNSHARP_MASK(image, sigma, amount, [threshold])` | object | sharper edges |
| `FILTER.SOBEL(image, [way])` | object | edges |
| `FILTER.LAPLACIAN(image, [size])` | object | edges in all directions |
| `FILTER.CANNY(image, low, high)` | object | edges as thin lines |
| `FILTER.CONVOLVE(image, kernel)` | object | your own filter |
| `FILTER.ERODE(image, size)` | object | bright parts shrink |
| `FILTER.DILATE(image, size)` | object | bright parts grow |
| `FILTER.OPEN(image, size)` | object | small bright specks go |
| `FILTER.CLOSE(image, size)` | object | small dark holes go |
| `FILTER.FFT(image, mask)` | object | through the frequencies |
| `COLOR.CONVERT(image, to, [from])` | object | RGB, BGR, HSV, HSL, LAB, YUV, YCbCr, CMYK, GRAY |
| `COLOR.SPLIT(image)` | object | one picture for every channel |
| `COLOR.MERGE(channel ..)` | object | one picture of the channels |
| `COLOR.BRIGHTNESS(image, change)` | object | lighter or darker |
| `COLOR.CONTRAST(image, factor)` | object | more or less contrast |
| `COLOR.GAMMA(image, gamma)` | object | lifts the dark parts |
| `COLOR.HUE(image, degrees)` | object | turns the colours |
| `COLOR.SATURATION(image, factor)` | object | more or less colour |
| `COLOR.INVERT(image)` | object | the negative |
| `COLOR.THRESHOLD(image, level, [low], [high])` | object | only two brightnesses |
| `COLOR.HISTOGRAM(image, [parts])` | object | how often every brightness is there |
| `COLOR.HIST_EQ(image, [limit])` | object | spreads the brightnesses |
| `COLOR.APPLY_LUT(image, table)` | object | colours through a table |
| `RASTERIZE(points, width, height, [value])` | object | a filled shape as a picture |
| `RASTER.TILE(image, width, height)` | object | cuts into tiles |
| `RASTER.MOSAIC(tiles, columns)` | object | puts tiles together |
| `RASTER.TEXT(text, [size], [colour], [ground])` | object | a text as a picture |
| `VIDEO.FPS(video)` | number | pictures per second |
| `VIDEO.DURATION(video)` | number | in seconds |
| `VIDEO.FRAME_COUNT(video)` | number | how many pictures |
| `VIDEO.FRAME(video, number)` | object | one picture, from 0 |
| `VIDEO.FRAME_AT(video, seconds)` | object | the picture at a time |
| `VIDEO.TRIM(video, from, to)` | object | a part, in seconds |
| `VIDEO.REVERSE(video)` | object | backwards |
| `VIDEO.SPEED(video, factor, [fps])` | object | faster or slower |
| `VIDEO.SET_FPS(video, fps, [old])` | object | other pictures per second |
| `VIDEO.KEYFRAMES(video, [limit])` | object | pictures that differ much from the last one |
| `VIDEO.SCENE_CUTS(video, [limit])` | object | seconds at which the scene changes |
| `VIDEO.TO_FRAMES(video, [from], [to], [step])` | object | its pictures |
| `VIDEO.FROM_FRAMES(frames, fps)` | object | a film of pictures |
| `VIDEO.CONCAT(video ..)` | object | one behind the other |
| `VIDEO.STABILIZE(video, [reach])` | object | without shaking |
| `VIDEO.OPTICAL_FLOW(video, [reach], [size])` | object | how the picture moves |
| `AUDIO(samples, rate)` | object | a sound of numbers |
| `AUDIO.SAMPLE_RATE(audio)` | number | samples per second |
| `AUDIO.CHANNELS(audio)` | number | 1 mono, 2 stereo |
| `AUDIO.DURATION(audio)` | number | in seconds |
| `AUDIO.SAMPLES(audio, [from], [to])` | object | its numbers |
| `AUDIO.LOWPASS(audio, hertz, [order])` | object | only the low tones |
| `AUDIO.HIGHPASS(audio, hertz, [order])` | object | only the high tones |
| `AUDIO.BANDPASS(audio, low, high, [order])` | object | only the tones between |
| `AUDIO.NOTCH(audio, hertz, [q])` | object | takes one tone out |
| `AUDIO.EQ(audio, bands)` | object | [[hertz, decibel, q], ..] |
| `AUDIO.GAIN(audio, decibel)` | object | louder or softer |
| `AUDIO.NORMALIZE(audio, [lufs])` | object | to the usual loudness |
| `AUDIO.LOUDNESS(audio)` | number | in LUFS |
| `AUDIO.RESAMPLE(audio, rate)` | object | another sample rate |
| `AUDIO.TIME_STRETCH(audio, factor)` | object | faster, as high as before |
| `AUDIO.PITCH_SHIFT(audio, semitones)` | object | higher, as long as before |
| `AUDIO.DENOISE(audio, [noise])` | object | without noise |
| `AUDIO.TRIM(audio, from, [to])` | object | a part, in seconds |
| `AUDIO.CONCAT(audio ..)` | object | one behind the other |
| `AUDIO.MONO(audio)` | object | one channel |
| `AUDIO.PEAKS(audio, [count])` | object | lowest and highest of every part, to draw the wave |
| `AUDIO.STFT(audio, [size], [hop], [window])` | object | the tones of every moment, as complex numbers |
| `AUDIO.ISTFT(tones, hop, [window], [length])` | object | back to samples |
| `AUDIO.SPECTROGRAM(audio, [size], [hop], [window])` | object | how strong every tone is at every moment |
| `AUDIO.MEL_SPECTROGRAM(audio, [bands], [size], [hop])` | object | the same as we hear it |
| `AUDIO.MFCC(audio, [count], [size], [hop])` | object | a few numbers for the sound of a voice |
| `MEDIA.EXIF(file)` | object | what a camera wrote into the picture |
| `MEDIA.GPS(file)` | object | where it was taken |
| `MEDIA.THUMBNAIL(file)` | object | the small picture inside it |
| `MEDIA.TAGS(file)` | object | title, artist, album .. |
| `MEDIA.SET_TAGS(file, tags)` | object | writes them into MP3, FLAC, Ogg, MP4, WAV or PNG |
| `MEDIA.SET_EXIF(file, entries)` | object | writes camera entries into a JPEG, PNG or WebP picture; null takes one out |
| `MEDIA.STRIP(file)` | object | the file without what is written about it |
| `MEDIA.COVER(file)` | object | the picture in a sound file |
| `MEDIA.STREAMS(file)` | object | what runs side by side in a film or sound |

## Vision

| Function | Gives | |
|---|---|---|
| `IMAGE.THRESHOLD_LEVEL(image, [method])` | number | the brightness that parts dark from light: otsu, li, yen, triangle, isodata, entropy or mean |
| `COLOR.THRESHOLD_AUTO(image, [method])` | object | only two brightnesses, parted there |
| `FILTER.ADAPTIVE_THRESHOLD(image, [size], [less], [way])` | object | two brightnesses, compared with the surroundings |
| `FILTER.NIBLACK(image, [size], [k])` | object | the same with the spread of the surroundings |
| `FILTER.SAUVOLA(image, [size], [k])` | object | the same for written pages |
| `FILTER.HYSTERESIS(image, low, high)` | object | what is bright, and what hangs together with it |
| `FILTER.SCHARR(image)` | object | edges |
| `FILTER.PREWITT(image)` | object | edges |
| `FILTER.ROBERTS(image)` | object | edges of single points |
| `FILTER.GABOR(image, wavelength, [angle], [sigma], [round])` | object | how strong a pattern of stripes is |
| `FILTER.DOG(image, small_sigma, [large_sigma])` | object | the difference of two soft pictures |
| `FILTER.LOG(image, sigma)` | object | spots of one size |
| `FILTER.RANK(image, size, [share])` | object | 0 the darkest around, 0.5 the middle one, 1 the brightest |
| `FILTER.GRADIENT(image, [size])` | object | the brightest less the darkest around |
| `FILTER.TOPHAT(image, [size])` | object | small bright things |
| `FILTER.BLACKHAT(image, [size])` | object | small dark things |
| `FILTER.EMBOSS(image)` | object | as if pressed into paper |
| `FILTER.DIFFUSE(image, [turns], [edge])` | object | smooths but not across edges |
| `FILTER.TV(image, [weight], [turns])` | object | less noise, sharp edges |
| `FILTER.WIENER(image, [radius], [noise])` | object | less noise where little happens |
| `FILTER.ENTROPY(image, [size])` | object | how mixed the surroundings are |
| `IMAGE.LABEL(image, [neighbours])` | object | a number for every piece |
| `IMAGE.REGIONS(image, [neighbours], [least])` | object | size, place and form of every piece |
| `IMAGE.CONTOURS(image, [neighbours], [least])` | object | the points around every piece |
| `IMAGE.DISTANCE(image)` | object | how far it is to the background |
| `IMAGE.SKELETON(image)` | object | only the lines in the middle |
| `IMAGE.FILL_HOLES(image, [most])` | object | without holes |
| `IMAGE.REMOVE_SMALL(image, [least])` | object | without small pieces |
| `IMAGE.WATERSHED(image, [marks])` | object | parts pieces that touch |
| `IMAGE.SLIC(image, pieces, [squareness], [turns])` | object | pieces of even colour |
| `IMAGE.FLOOD_FILL(image, x, y, colour, [tolerance])` | object | a new colour for a connected part |
| `IMAGE.MOMENTS(image)` | object | middle, spread and Hu's numbers of a form |
| `IMAGE.INPAINT(image, mask, [turns])` | object | fills what the mask covers from around it |
| `CONTOUR.AREA(points)` | number | the area inside |
| `CONTOUR.LENGTH(points, [closed])` | number | the way around |
| `CONTOUR.SIMPLIFY(points, distance)` | object | fewer points |
| `CONTOUR.HULL(points)` | object | as a rubber band around them |
| `CONTOUR.BOX(points)` | object | the smallest turned rectangle |
| `CONTOUR.CIRCLE(points)` | object | the smallest circle |
| `IMAGE.CORNERS(image, [count], [method], [apart])` | object | shi, harris or fast |
| `IMAGE.FEATURES(image, [count])` | object | points that are found again, with their marks |
| `IMAGE.MATCH(image, other, [ratio], [count])` | object | the same points in two pictures |
| `IMAGE.HOMOGRAPHY(pairs, [tolerance])` | object | the matrix for IMAGE.WARP from pairs of points |
| `IMAGE.LINES(edges, [count], [votes])` | object | straight lines: distance, angle, votes |
| `IMAGE.CIRCLES(image, least, most, [count])` | object | x, y, radius, share of the edge |
| `IMAGE.FIND(image, piece, [count], [least])` | object | where a smaller picture lies |
| `IMAGE.ALIGN(image, other)` | object | how far the second one has moved |
| `IMAGE.HOG(image, [cell], [directions])` | object | directions of the edges, as a vector |
| `IMAGE.LBP(image)` | object | how often each small pattern is there |
| `IMAGE.GLCM(image, [x], [y], [levels])` | object | numbers for the texture |
| `IMAGE.INTEGRAL(image)` | object | sums from the corner |
| `IMAGE.RADON(image, [angles])` | object | sums along lines |
| `COLOR.POSTERIZE(image, levels)` | object | few steps of brightness |
| `COLOR.SOLARIZE(image, [level])` | object | inverts what is bright |
| `COLOR.SEPIA(image)` | object | as an old photo |
| `COLOR.AUTOCONTRAST(image, [cut], [together])` | object | from black to white |
| `COLOR.SIGMOID(image, [gain], [middle])` | object | more contrast in the middle |
| `COLOR.LOG(image, [gain])` | object | lifts the dark parts |
| `COLOR.WHITE_BALANCE(image)` | object | without a tinge |
| `COLOR.MATCH(image, like)` | object | the colours of another picture |
| `COLOR.MAP(image, [map])` | object | viridis, jet, hot, cool, coolwarm, hsv, bone or gray for the brightness |
| `COLOR.IN_RANGE(image, low, high)` | object | white where the colour lies between two |
| `COLOR.QUANTIZE(image, colours, [dither])` | object | only so many colours |
| `COLOR.PALETTE(image, count)` | object | the main colours and their shares |
| `IMAGE.POLAR(image, [x], [y], [radius], [log])` | object | angles as lines, distances as columns |
| `IMAGE.SWIRL(image, strength, [radius])` | object | turned around the middle |
| `IMAGE.REMAP(image, xs, ys)` | object | every point from where two lists say |
| `IMAGE.BLEND(image, upper, [mode], [seen])` | object | normal, multiply, screen, overlay, softlight .. |
| `IMAGE.OVERLAY(image, upper, [x], [y], [seen])` | object | a picture on a picture |
| `IMAGE.DRAW_LINE(image, x1, y1, x2, y2, [colour], [width])` | object | a line |
| `IMAGE.DRAW_RECTANGLE(image, x, y, width, height, [colour], [line])` | object | line 0: filled |
| `IMAGE.DRAW_ELLIPSE(image, x, y, across, down, [colour], [line])` | object | around x, y |
| `IMAGE.DRAW_POLYGON(image, points, [colour], [line])` | object | through points |
| `IMAGE.DRAW_TEXT(image, x, y, text, [colour], [size])` | object | letters |
| `IMAGE.ORIENT(image, [orientation])` | object | upright, as the camera was held |
| `IMAGE.STATS(image)` | object | smallest, largest, mean and spread of every channel |
| `IMAGE.ENTROPY(image)` | number | how mixed it is, in bits |
| `IMAGE.SHARPNESS(image)` | number | small: blurred |
| `IMAGE.COLORFULNESS(image)` | number | 0: grey |
| `IMAGE.NOISE(image)` | number | how strong the noise is |
| `BOXES.IOU(a, b)` | object | how much boxes cover each other |
| `BOXES.NMS(boxes, scores, [most])` | object | the best boxes that do not cover each other |
| `IMAGE.DETECT(image, model, [wishes])` | object | finds things with a trained network of your own, an ONNX file |
| `MODEL.RUN(model, input ..)` | object | what a trained network answers |
| `MODEL.INFO(model)` | object | what a trained network takes and gives |

## Math

| Function | Gives | |
|---|---|---|
| `ABS(number)` | number | the number without its sign |
| `SIGN(number)` | number | -1, 0 or 1 |
| `INT(number)` | number | down to a whole number |
| `TRUNC(number, [digits])` | number | cuts digits off |
| `ROUND(number, [digits])` | number | rounds, a 5 away from zero |
| `ROUNDUP(number, [digits])` | number | rounds away from zero |
| `ROUNDDOWN(number, [digits])` | number | rounds towards zero |
| `MROUND(number, multiple)` | number | to the nearest multiple |
| `EVEN(number)` | number | up to an even number |
| `ODD(number)` | number | up to an odd number |
| `CEILING(number, [step])` | number | up to a multiple of the step |
| `CEILING.MATH(number, [step], [mode])` | number | up to a multiple of the step |
| `CEILING.PRECISE(number, [step])` | number | up to a multiple of the step |
| `ISO.CEILING(number, [step])` | number | up to a multiple of the step |
| `FLOOR(number, [step])` | number | down to a multiple of the step |
| `FLOOR.MATH(number, [step], [mode])` | number | down to a multiple of the step |
| `FLOOR.PRECISE(number, [step])` | number | down to a multiple of the step |
| `MOD(number, divisor)` | number | the rest of a division, with the sign of the divisor |
| `QUOTIENT(number, divisor)` | number | the whole part of a division |
| `POWER(number, power)` | number | a number to a power |
| `SQRT(number)` | number | the square root |
| `SQRTPI(number)` | number | the square root of the number times pi |
| `EXP(number)` | number | e to a power |
| `LN(number)` | number | the natural logarithm |
| `LOG10(number)` | number | the logarithm to 10 |
| `LOG(number, [base])` | number | the logarithm to a base |
| `PI()` | number | 3.14159.. |
| `SIN(angle)` | number | sine |
| `COS(angle)` | number | cosine |
| `TAN(angle)` | number | tangent |
| `ASIN(number)` | number | the angle of a sine |
| `ACOS(number)` | number | the angle of a cosine |
| `ATAN(number)` | number | the angle of a tangent |
| `ATAN2(x, y)` | number | the angle of a point |
| `SINH(number)` | number | hyperbolic sine |
| `COSH(number)` | number | hyperbolic cosine |
| `TANH(number)` | number | hyperbolic tangent |
| `ASINH(number)` | number | inverse of SINH |
| `ACOSH(number)` | number | inverse of COSH |
| `ATANH(number)` | number | inverse of TANH |
| `COT(angle)` | number | cotangent |
| `SEC(angle)` | number | secant |
| `CSC(angle)` | number | cosecant |
| `COTH(number)` | number | hyperbolic cotangent |
| `SECH(number)` | number | hyperbolic secant |
| `CSCH(number)` | number | hyperbolic cosecant |
| `ACOT(number)` | number | the angle of a cotangent |
| `ACOTH(number)` | number | inverse of COTH |
| `DEGREES(angle)` | number | from radians to degrees |
| `RADIANS(angle)` | number | from degrees to radians |
| `GCD(numbers)` | number | the greatest common divisor |
| `LCM(numbers)` | number | the least common multiple |
| `FACT(number)` | number | 1 * 2 * .. up to the number |
| `FACTDOUBLE(number)` | number | every second factor only |
| `COMBIN(number, chosen)` | number | ways to choose some of them |
| `COMBINA(number, chosen)` | number | ways to choose when each may be taken again |
| `MULTINOMIAL(number ..)` | number | ways to deal out groups of these sizes |
| `ROMAN(number, [form])` | text | as a Roman number |
| `ARABIC(text)` | number | of a Roman number |
| `BASE(number, radix, [length])` | text | written with another base |
| `DECIMAL(text, radix)` | number | read from another base |
| `RAND()` | number | a random number from 0 to 1 |
| `RANDBETWEEN(low, high)` | number | a random whole number |
| `SERIESSUM(x, n, m, coefficients)` | number | the sum of a power series |
| `SUM(numbers ..)` | number | adds up |
| `PRODUCT(numbers)` | number | multiplies |
| `SUMSQ(numbers)` | number | adds up the squares |
| `SUMPRODUCT(column ..)` | number | multiplies columns row by row and adds up |
| `SUMX2MY2(x, y)` | number | the sum of x^2 - y^2 |
| `SUMX2PY2(x, y)` | number | the sum of x^2 + y^2 |
| `SUMXMY2(x, y)` | number | the sum of (x - y)^2 |
| `SUMIF(column, condition, [numbers])` | number | adds up where a condition holds |
| `SUMIFS(numbers, column, condition ..)` | number | adds up where all conditions hold |
| `SUBTOTAL(function, column)` | number | 1 AVERAGE, 2 COUNT, 3 COUNTA, 4 MAX, 5 MIN, 6 PRODUCT, 7 STDEV.S, 8 STDEV.P, 9 SUM, 10 VAR.S, 11 VAR.P of the rows that are left |
| `AGGREGATE(function, options, column, [k])` | number | like SUBTOTAL, also 12 MEDIAN, 13 MODE.SNGL, 14 LARGE, 15 SMALL, 16 PERCENTILE.INC, 17 QUARTILE.INC, 18 PERCENTILE.EXC, 19 QUARTILE.EXC; errors do not count |
| `PERCENTOF(part, all)` | number | the sum of a part as a share of all |

## Matrix

| Function | Gives | |
|---|---|---|
| `VEC(number ..)` | object | a vector of numbers |
| `MAT(rows, columns, number ..)` | object | a matrix, row by row |
| `VEC.DOT(a, b)` | number | the inner product |
| `VEC.CROSS(a, b)` | object | the cross product |
| `VEC.OUTER(a, b)` | object | the outer product |
| `VEC.COSINE(a, b)` | number | how much two vectors point the same way |
| `VEC.NORM(list, [kind])` | number | the length |
| `VEC.L2_DISTANCE(a, b)` | number | the distance |
| `MAT.MUL(a, b)` | object | the product of two matrices |
| `MAT.FROM_ELEMENTS(elements)` | object | a matrix from rows of row, column and value |
| `MAT.DET(matrix)` | number | the determinant |
| `MAT.INV(matrix)` | object | the inverse |
| `MAT.TRACE(matrix)` | number | the sum of the diagonal |
| `MAT.RANK(matrix)` | number | the rank |
| `MAT.PINV(matrix)` | object | the pseudoinverse |
| `MAT.SOLVE(matrix, right)` | object | solves linear equations |
| `MAT.EIG(matrix)` | object | eigenvalues and eigenvectors |
| `MAT.SVD(matrix)` | object | singular values |
| `MAT.QR(matrix)` | object | QR factors |
| `MAT.CHOLESKY(matrix)` | object | Cholesky factor |
| `MAT.LU(matrix)` | object | LU factors |
| `MAT.DIAG(matrix)` | object | the diagonal, or a matrix with it |
| `MAT.COND(matrix)` | number | the condition number |
| `MAT.EXP(matrix)` | object | e to a matrix |
| `MAT.LOG(matrix)` | object | the logarithm of a matrix |
| `MAT.SQRT(matrix)` | object | the matrix whose square it is |
| `MAT.COS(matrix)` | object | the cosine of a matrix |
| `MAT.SIN(matrix)` | object | the sine of a matrix |
| `MAT.COSH(matrix)` | object | the hyperbolic cosine of a matrix |
| `MAT.SINH(matrix)` | object | the hyperbolic sine of a matrix |
| `MAT.SIGN(matrix)` | object | the sign of a matrix |
| `MAT.POWER(matrix, times)` | object | times itself, below 0 with the inverse |
| `MAT.SCHUR(matrix)` | object | Schur factors t and z |
| `MAT.HESSENBERG(matrix)` | object | Hessenberg factors h and q |
| `MAT.POLAR(matrix)` | object | a turn u and a stretch p |
| `MAT.LDL(matrix)` | object | factors l and d of a symmetric matrix |
| `MAT.EIGVALS(matrix)` | object | only the eigenvalues |
| `MAT.SVDVALS(matrix)` | object | only the singular values |
| `MAT.SLOGDET(matrix)` | object | the sign and the logarithm of the determinant |
| `MAT.LOGDET(matrix)` | number | the logarithm of the determinant |
| `MAT.NORM(matrix, [kind])` | number | its size: fro, nuc, inf, -inf, 1, -1, 2, -2 |
| `MAT.NULL_SPACE(matrix)` | object | what it turns into 0 |
| `MAT.ORTH(matrix)` | object | directions that its columns span |
| `MAT.LSTSQ(matrix, right)` | object | the best answer of too many or too few equations |
| `MAT.SOLVE_TRIANGULAR(matrix, right, [lower], [unit])` | object | equations with a triangular matrix |
| `MAT.CHOLESKY_SOLVE(factor, right)` | object | equations from the Cholesky factor |
| `MAT.SYLVESTER(a, b, q)` | object | the x with a x + x b = q |
| `MAT.LYAPUNOV(a, q)` | object | the x with a x + x a' = q |
| `MAT.DLYAPUNOV(a, q)` | object | the x with x = a x a' + q |
| `MAT.CARE(a, b, q, r)` | object | the Riccati equation of control, continuous |
| `MAT.DARE(a, b, q, r)` | object | the Riccati equation of control, step by step |
| `MAT.GEIG(a, b)` | object | eigenvalues of a v = l b v, both symmetric |
| `MAT.PROCRUSTES(a, b)` | object | the turn that brings a nearest to b |
| `MAT.KRON(a, b)` | object | every number of a times all of b |
| `MAT.KHATRI_RAO(a, b)` | object | the same column by column |
| `MAT.BLOCK_DIAG(matrix ..)` | object | matrices along the diagonal |
| `MAT.CHAIN(matrix ..)` | object | a product of many in the cheapest order |
| `MAT.TOEPLITZ(column, [row])` | object | the same along every diagonal |
| `MAT.HANKEL(column, [row])` | object | the same along every rising diagonal |
| `MAT.CIRCULANT(column)` | object | every column moved on by one |
| `MAT.VANDER(list, [columns], [rising])` | object | powers of numbers |
| `MAT.COMPANION(polynomial)` | object | the matrix whose eigenvalues are its zeros |
| `MAT.HILBERT(size)` | object | 1 / (row + column + 1) |
| `MAT.PASCAL(size)` | object | the triangle of Pascal |
| `MAT.HADAMARD(size)` | object | 1 and -1, all rows upright to each other |
| `MAT.CDIST(a, [b], [way], [power])` | object | distances of all rows from all rows |
| `MAT.COV(matrix, [ddof], [by_column])` | object | covariances of the rows |
| `MAT.CORR(matrix, [by_column])` | object | correlations of the rows |
| `MAT.PCA(matrix, [count])` | object | principal components |
| `MAT.ASSIGN(cost, [largest])` | object | a column of its own for every row, for the least sum |
| `VEC.DISTANCE(a, b, [way], [power])` | number | the distance: euclidean, cityblock, cosine .. |
| `VEC.WASSERSTEIN(a, b)` | number | how much must be moved from one distribution to the other |

## Sound

| Function | Gives | |
|---|---|---|
| `AUDIO.RMS(audio, [size], [hop])` | object | how strong it is at every moment |
| `AUDIO.ZERO_CROSSINGS(audio, [size], [hop])` | object | how often it goes through 0 |
| `AUDIO.CENTROID(audio, [size], [hop])` | object | the middle of its tones, in hertz |
| `AUDIO.BANDWIDTH(audio, [size], [hop])` | object | how wide its tones spread |
| `AUDIO.ROLLOFF(audio, [size], [hop], [share])` | object | below it lies this share of the tones |
| `AUDIO.FLATNESS(audio, [size], [hop])` | object | 1 noise, 0 a tone |
| `AUDIO.CONTRAST(audio, [size], [hop])` | object | loud against quiet tones in seven bands |
| `AUDIO.CHROMA(audio, [size], [hop])` | object | C, C sharp .. B, whatever the octave |
| `AUDIO.TONNETZ(audio, [size], [hop])` | object | the harmony as six numbers |
| `AUDIO.ONSET_STRENGTH(audio, [hop])` | object | how strongly tones begin |
| `AUDIO.ONSETS(audio, [hop], [delta])` | object | the seconds at which tones begin |
| `AUDIO.TEMPO(audio, [hop])` | number | beats in a minute |
| `AUDIO.BEATS(audio, [hop], [tempo])` | object | the seconds of the beats |
| `AUDIO.PITCH(audio, [lowest], [highest], [hop], [unlike])` | object | the tone of a voice, in hertz |
| `AUDIO.CQT(audio, [lowest], [tones], [octave], [hop])` | object | how strong every tone of the scale is |
| `AUDIO.HARMONIC(audio, [margin])` | object | only the tones |
| `AUDIO.PERCUSSIVE(audio, [margin])` | object | only the blows |
| `AUDIO.GRIFFIN_LIM(spectrogram, hop, [turns], [rate])` | object | a sound from a spectrogram |
| `AUDIO.DELTA(features, [width])` | object | how features change |
| `AUDIO.TO_DB(list, [zero], [depth])` | object | strengths as decibel |
| `AUDIO.FROM_DB(list, [zero])` | object | decibel as strengths |
| `AUDIO.MEL_FILTERS(rate, [size], [bands])` | object | the matrix of the mel scale |
| `AUDIO.DTW(a, b)` | object | two rows laid on each other |
| `AUDIO.SNR(clean, other)` | number | how much noise was added, in decibel |
| `AUDIO.SI_SDR(clean, other)` | number | the same, however loud the other is |
| `AUDIO.CREST(audio)` | number | the highest sample against the mean strength |
| `AUDIO.PEAK_DB(audio)` | number | the highest sample in decibel |
| `AUDIO.FIND_SILENCE(audio, [decibel], [least])` | object | from, to of every silence |
| `AUDIO.SPLIT(audio, [decibel], [least])` | object | from, to of what is not silent |
| `AUDIO.PREEMPHASIS(audio, [k])` | object | lifts the high tones |
| `AUDIO.DEEMPHASIS(audio, [k])` | object | and back |
| `AUDIO.MULAW_ENCODE(audio, [levels])` | object | as whole numbers |
| `AUDIO.MULAW_DECODE(numbers, [levels])` | object | and back |
| `AUDIO.FADE(audio, [in], [out], [way])` | object | softly in and out: linear, sine or log |
| `AUDIO.REVERSE(audio)` | object | backwards |
| `AUDIO.REPEAT(audio, times)` | object | again and again |
| `AUDIO.PAN(audio, place)` | object | -1 left, 1 right |
| `AUDIO.CHANNEL(audio, number)` | object | one channel, from 0 |
| `AUDIO.STRIP(audio, [decibel])` | object | without silence at both ends |
| `AUDIO.COMPRESS(audio, [decibel], [ratio], [attack], [release], [louder])` | object | loud parts softer |
| `AUDIO.LIMIT(audio, [decibel], [release])` | object | never louder than that |
| `AUDIO.GATE(audio, [decibel], [attack], [release])` | object | silent where it is quiet |
| `AUDIO.ECHO(audio, [seconds], [share])` | object | an echo |
| `AUDIO.REVERB(audio, [room], [soft], [seen])` | object | as in a hall |
| `AUDIO.CHORUS(audio, [speed], [milliseconds], [share])` | object | as if several played |
| `AUDIO.FLANGER(audio, [speed], [milliseconds], [share])` | object | a comb that moves |
| `AUDIO.PHASER(audio, [speed], [share])` | object | phases that move |
| `AUDIO.TREMOLO(audio, [speed], [share])` | object | louder and softer |
| `AUDIO.VIBRATO(audio, [speed], [milliseconds])` | object | higher and lower |
| `AUDIO.OVERDRIVE(audio, [decibel])` | object | as an amplifier at its end |
| `AUDIO.BASS(audio, decibel, [hertz])` | object | more or less of the low tones |
| `AUDIO.TREBLE(audio, decibel, [hertz])` | object | more or less of the high tones |
| `AUDIO.REMOVE_DC(audio)` | object | around 0 |
| `AUDIO.CROSSFADE(audio, next, [seconds])` | object | one passes into the other |
| `AUDIO.OVERLAY(audio, other, [at], [decibel])` | object | both at once |
| `AUDIO.MERGE_CHANNELS(audio ..)` | object | one sound of several channels |
| `AUDIO.SILENCE(seconds, [rate], [channels])` | object | nothing to hear |
| `AUDIO.TONE(hertz, seconds, [rate], [shape], [strength])` | object | sine, square, saw or triangle |
| `AUDIO.CHIRP(from, to, seconds, [rate], [way], [strength])` | object | a tone that rises |
| `AUDIO.NOISE(seconds, [rate], [colour], [strength], [seed])` | object | white, pink or brown |
| `HZ_TO_MIDI(hertz)` | number | the number of a tone |
| `MIDI_TO_HZ(number)` | number | its frequency |
| `HZ_TO_NOTE(hertz)` | text | its name, as A4 |
| `NOTE_TO_HZ(name)` | number | the frequency of A4 |
| `HZ_TO_MEL(hertz)` | number | as high as we hear it |
| `MEL_TO_HZ(mel)` | number | and back |

## Finance

| Function | Gives | |
|---|---|---|
| `PV(rate, periods, payment, [future], [begin])` | number | the value of payments today |
| `FV(rate, periods, payment, [present], [begin])` | number | their value at the end |
| `PMT(rate, periods, present, [future], [begin])` | number | the payment of each period |
| `NPER(rate, payment, present, [future], [begin])` | number | how many periods |
| `RATE(periods, payment, present, [future], [begin], [guess])` | number | the interest of each period |
| `IPMT(rate, period, periods, present, [future], [begin])` | number | the interest in a payment |
| `PPMT(rate, period, periods, present, [future], [begin])` | number | what a payment takes off the debt |
| `ISPMT(rate, period, periods, present)` | number | the interest with equal parts |
| `CUMIPMT(rate, periods, present, from, to, begin)` | number | the interest of several payments |
| `CUMPRINC(rate, periods, present, from, to, begin)` | number | what several payments take off |
| `NPV(rate, values)` | number | the value today of later payments |
| `XNPV(rate, values, dates)` | number | the same with dates |
| `IRR(values, [guess])` | number | the rate of return |
| `XIRR(values, dates, [guess])` | number | the same with dates |
| `MIRR(values, finance, reinvest)` | number | the rate when gains are put in again |
| `FVSCHEDULE(principal, rates)` | number | growth with changing rates |
| `SLN(cost, rest, life)` | number | equal depreciation |
| `SYD(cost, rest, life, period)` | number | depreciation by the sum of the years |
| `DB(cost, rest, life, period, [month])` | number | depreciation by a fixed rate |
| `DDB(cost, rest, life, period, [factor])` | number | depreciation by a double rate |
| `VDB(cost, rest, life, from, to, [factor], [no_switch])` | number | depreciation over several periods |
| `AMORLINC(cost, bought, first, rest, period, rate, [basis])` | number | French depreciation |
| `AMORDEGRC(cost, bought, first, rest, period, rate, [basis])` | number | French depreciation with a factor |
| `EFFECT(rate, periods)` | number | the yearly rate with compound interest |
| `NOMINAL(rate, periods)` | number | its inverse |
| `RRI(periods, present, future)` | number | the rate of a growth |
| `PDURATION(rate, present, future)` | number | periods until a value is reached |
| `DOLLARDE(price, fraction)` | number | a price in fractions as a decimal number |
| `DOLLARFR(price, fraction)` | number | its inverse |
| `PRICE(settlement, maturity, rate, yield, redemption, frequency, [basis])` | number | the price of a bond |
| `YIELD(settlement, maturity, rate, price, redemption, frequency, [basis])` | number | its yield |
| `DURATION(settlement, maturity, coupon, yield, frequency, [basis])` | number | its duration |
| `MDURATION(settlement, maturity, coupon, yield, frequency, [basis])` | number | its modified duration |
| `ACCRINT(issue, first, settlement, rate, par, frequency, [basis], [from_issue])` | number | interest that is not paid yet |
| `ACCRINTM(issue, settlement, rate, [par], [basis])` | number | the same, paid at the end |
| `DISC(settlement, maturity, price, redemption, [basis])` | number | the discount rate |
| `INTRATE(settlement, maturity, investment, redemption, [basis])` | number | the interest rate |
| `RECEIVED(settlement, maturity, investment, discount, [basis])` | number | what is paid at the end |
| `PRICEDISC(settlement, maturity, discount, redemption, [basis])` | number | the price with a discount |
| `YIELDDISC(settlement, maturity, price, redemption, [basis])` | number | its yield |
| `PRICEMAT(settlement, maturity, issue, rate, yield, [basis])` | number | the price with interest at the end |
| `YIELDMAT(settlement, maturity, issue, rate, price, [basis])` | number | its yield |
| `TBILLEQ(settlement, maturity, discount)` | number | the yield of a treasury bill like a bond |
| `TBILLPRICE(settlement, maturity, discount)` | number | its price |
| `TBILLYIELD(settlement, maturity, price)` | number | its yield |
| `COUPDAYBS(settlement, maturity, frequency, [basis])` | number | days since the last coupon |
| `COUPDAYS(settlement, maturity, frequency, [basis])` | number | days of the coupon period |
| `COUPDAYSNC(settlement, maturity, frequency, [basis])` | number | days to the next coupon |
| `COUPNCD(settlement, maturity, frequency, [basis])` | date | the next coupon |
| `COUPPCD(settlement, maturity, frequency, [basis])` | date | the last coupon |
| `COUPNUM(settlement, maturity, frequency, [basis])` | number | how many coupons are left |
| `ODDFPRICE(settlement, maturity, issue, first, rate, yield, redemption, frequency, [basis])` | number | the price with an odd first period |
| `ODDFYIELD(settlement, maturity, issue, first, rate, price, redemption, frequency, [basis])` | number | its yield |
| `ODDLPRICE(settlement, maturity, last, rate, yield, redemption, frequency, [basis])` | number | the price with an odd last period |
| `ODDLYIELD(settlement, maturity, last, rate, price, redemption, frequency, [basis])` | number | its yield |

## Engineering

| Function | Gives | |
|---|---|---|
| `CONVERT(number, from, to)` | number | between units, such as "mi" to "km" |
| `EUROCONVERT(number, from, to, [all_digits], [digits])` | number | between the euro and the currencies it took the place of, such as "DEM" |
| `DELTA(a, [b])` | number | 1 when equal |
| `GESTEP(number, [step])` | number | 1 from the step on |
| `ERF(low, [high])` | number | the error function |
| `ERF.PRECISE(x)` | number | the error function |
| `ERFC(x)` | number | 1 - ERF |
| `ERFC.PRECISE(x)` | number | 1 - ERF |
| `BESSELI(x, order)` | number | modified Bessel function |
| `BESSELJ(x, order)` | number | Bessel function |
| `BESSELK(x, order)` | number | modified Bessel function |
| `BESSELY(x, order)` | number | Bessel function |
| `BIN2DEC(number)` | number | from base 2 to 10 |
| `BIN2HEX(number, [length])` | text | from base 2 to 16 |
| `BIN2OCT(number, [length])` | text | from base 2 to 8 |
| `DEC2BIN(number, [length])` | text | from base 10 to 2 |
| `DEC2HEX(number, [length])` | text | from base 10 to 16 |
| `DEC2OCT(number, [length])` | text | from base 10 to 8 |
| `HEX2BIN(number, [length])` | text | from base 16 to 2 |
| `HEX2DEC(number)` | number | from base 16 to 10 |
| `HEX2OCT(number, [length])` | text | from base 16 to 8 |
| `OCT2BIN(number, [length])` | text | from base 8 to 2 |
| `OCT2DEC(number)` | number | from base 8 to 10 |
| `OCT2HEX(number, [length])` | text | from base 8 to 16 |
| `BITAND(a, b)` | number | bits that both have |
| `BITOR(a, b)` | number | bits that one has |
| `BITXOR(a, b)` | number | bits that only one has |
| `BITLSHIFT(number, places)` | number | bits to the left |
| `BITRSHIFT(number, places)` | number | bits to the right |
| `COMPLEX(real, imaginary, [letter])` | text | a complex number as a text |
| `IMREAL(number)` | number | its real part |
| `IMAGINARY(number)` | number | its imaginary part |
| `IMABS(number)` | number | its length |
| `IMARGUMENT(number)` | number | its angle |
| `IMCONJUGATE(number)` | text | mirrored |
| `IMSUM(number ..)` | text | adds |
| `IMSUB(a, b)` | text | subtracts |
| `IMPRODUCT(number ..)` | text | multiplies |
| `IMDIV(a, b)` | text | divides |
| `IMPOWER(number, power)` | text | to a power |
| `IMSQRT(number)` | text | square root |
| `IMEXP(number)` | text | e to it |
| `IMLN(number)` | text | natural logarithm |
| `IMLOG10(number)` | text | logarithm to 10 |
| `IMLOG2(number)` | text | logarithm to 2 |
| `IMSIN(number)` | text | sine |
| `IMCOS(number)` | text | cosine |
| `IMTAN(number)` | text | tangent |
| `IMCOT(number)` | text | cotangent |
| `IMSEC(number)` | text | secant |
| `IMCSC(number)` | text | cosecant |
| `IMSINH(number)` | text | hyperbolic sine |
| `IMCOSH(number)` | text | hyperbolic cosine |
| `IMSECH(number)` | text | hyperbolic secant |
| `IMCSCH(number)` | text | hyperbolic cosecant |

## Text

| Function | Gives | |
|---|---|---|
| `LEN(text)` | number | how many characters |
| `LENB(text)` | number | how many bytes: letters of East Asia count twice |
| `LEFTB(text, [bytes])` | text | the first bytes |
| `RIGHTB(text, [bytes])` | text | the last bytes |
| `MIDB(text, start, bytes)` | text | bytes from the middle |
| `FINDB(what, text, [start])` | number | where it stands, in bytes |
| `SEARCHB(what, text, [start])` | number | the same as SEARCH, in bytes |
| `REPLACEB(text, start, bytes, new)` | text | puts another text into a place, in bytes |
| `ASC(text)` | text | wide letters of East Asia as narrow ones |
| `DBCS(text)` | text | narrow letters as wide ones |
| `JIS(text)` | text | the same as DBCS |
| `BAHTTEXT(number)` | text | an amount of baht in Thai words |
| `LEFT(text, [count])` | text | the first characters |
| `RIGHT(text, [count])` | text | the last characters |
| `MID(text, start, count)` | text | characters from the middle |
| `UPPER(text)` | text | in capitals |
| `LOWER(text)` | text | in small letters |
| `PROPER(text)` | text | every word with a capital |
| `TRIM(text)` | text | without needless blanks |
| `CLEAN(text)` | text | without control characters |
| `REPT(text, times)` | text | again and again |
| `CONCAT(values ..)` | text | puts texts together |
| `CONCATENATE(values ..)` | text | puts texts together |
| `TEXTJOIN(between, skip_blank, values ..)` | text | puts texts together with something between them |
| `FIND(what, text, [start])` | number | where it stands |
| `SEARCH(what, text, [start])` | number | where it stands: * and ? stand for anything, capitals do not matter |
| `REPLACE(text, start, count, new)` | text | puts another text into a place |
| `SUBSTITUTE(text, old, new, [which])` | text | every old text by a new one |
| `EXACT(a, b)` | logical | the same to the letter |
| `TEXT(value, format)` | text | written with a format such as #,##0.00 or yyyy-mm-dd |
| `FIXED(number, [digits], [plain])` | text | with so many digits |
| `DOLLAR(number, [digits])` | text | as money |
| `VALUE(text)` | number | the number in a text |
| `NUMBERVALUE(text, [decimal], [group])` | number | the number in a text of another language |
| `T(value)` | text | the value if it is a text |
| `CHAR(code)` | text | the character of a code |
| `CODE(text)` | number | the code of the first character |
| `UNICHAR(code)` | text | the character of a code |
| `UNICODE(text)` | number | the code of the first character |
| `TEXTBEFORE(text, mark, [which], [any_case], [to_end], [other])` | text | what stands before a mark |
| `TEXTAFTER(text, mark, [which], [any_case], [to_end], [other])` | text | what stands behind a mark |
| `TEXTPART(text, mark, which)` | text | one of the parts between marks |
| `ENCODEURL(text)` | text | for a web address |
| `REGEXTEST(text, pattern, [any_case])` | logical | a pattern fits somewhere |
| `REGEXEXTRACT(text, pattern, [what], [any_case])` | text | the first part that fits a pattern |
| `REGEXREPLACE(text, pattern, new, [which], [any_case])` | text | what fits a pattern by another text |
| `VALUETOTEXT(value, [strict])` | text | the value as a cell shows it |
| `STARTSWITH(text, start)` | logical | it begins with this |
| `ENDSWITH(text, end)` | logical | it ends with this |
| `CONTAINS(text, part)` | logical | this is in it |

## Neural network

| Function | Gives | |
|---|---|---|
| `NN.RELU(list)` | object | 0 below 0 |
| `NN.RELU6(list)` | object | between 0 and 6 |
| `NN.LEAKY_RELU(list, [slope])` | object | a small slope below 0 |
| `NN.ELU(list, [alpha])` | object | e to it below 0 |
| `NN.CELU(list, [alpha])` | object | the same with a smooth slope |
| `NN.SELU(list)` | object | keeps mean and variance |
| `NN.GELU(list, [tanh])` | object | times the normal distribution |
| `NN.SILU(list)` | object | x times its sigmoid |
| `NN.MISH(list)` | object | x tanh(ln(1 + e^x)) |
| `NN.SOFTPLUS(list, [beta])` | object | a smooth RELU |
| `NN.SOFTSIGN(list)` | object | x / (1 + abs(x)) |
| `NN.SIGMOID(list)` | object | between 0 and 1 |
| `NN.LOGSIGMOID(list)` | object | the logarithm of the sigmoid |
| `NN.HARDSIGMOID(list)` | object | the sigmoid of straight lines |
| `NN.HARDSWISH(list)` | object | SILU of straight lines |
| `NN.HARDTANH(list, [least], [most])` | object | between two numbers |
| `NN.SOFTSHRINK(list, [edge])` | object | nearer to 0 by so much |
| `NN.HARDSHRINK(list, [edge])` | object | 0 when nearer to 0 than this |
| `NN.TANHSHRINK(list)` | object | x - tanh(x) |
| `NN.THRESHOLD(list, [edge], [other])` | object | another value up to the edge |
| `NN.CONV1D(list, weights, [step], [padding], [dilation], [groups])` | object | a layer that goes along a line |
| `NN.CONV2D(list, weights, [step], [padding], [dilation], [groups])` | object | a layer that goes over a picture |
| `NN.CONV_TRANSPOSE1D(list, weights, [step], [padding], [dilation])` | object | the way back, longer again |
| `NN.CONV_TRANSPOSE2D(list, weights, [step], [padding], [dilation])` | object | the way back, larger again |
| `NN.MAX_POOL1D(list, [size], [step], [padding])` | object | the largest of every part |
| `NN.MAX_POOL2D(list, [size], [step], [padding])` | object | the largest of every part of a picture |
| `NN.AVG_POOL1D(list, [size], [step], [padding])` | object | the mean of every part |
| `NN.AVG_POOL2D(list, [size], [step], [padding])` | object | the mean of every part of a picture |
| `NN.LAYER_NORM(list, [dimensions], [eps])` | object | every example with mean 0 and variance 1 |
| `NN.RMS_NORM(list, [dimensions], [eps])` | object | every example with length 1 on average |
| `NN.BATCH_NORM(list, [eps])` | object | every channel with mean 0 and variance 1 |
| `NN.GROUP_NORM(list, groups, [eps])` | object | groups of channels with mean 0 and variance 1 |
| `NN.ATTENTION(query, key, value, [mask], [causal])` | object | scaled dot product attention |
| `NN.GLU(list, [axis])` | object | one half times the sigmoid of the other |
| `NN.POSITIONS(length, size, [base])` | object | sines and cosines that tell the place |
| `NN.CONFUSION(true, said, [classes])` | object | how often each class was taken for each |

## List

| Function | Gives | |
|---|---|---|
| `MUNIT(size)` | list | the matrix with ones on its diagonal |
| `SEQUENCE(rows, [columns], [start], [step])` | list | numbers one after another |
| `TRANSPOSE(list)` | list | rows become columns |
| `MMULT(a, b)` | list | the product of two matrices |
| `MDETERM(matrix)` | number | the determinant |
| `MINVERSE(matrix)` | list | the inverse |
| `FILTER(list, keep, [other])` | list | the rows for which a condition holds: FILTER(Sales, [amount] > 5) |
| `SORT(list, [column], [order], [by_column])` | list | in order; order -1: the largest first |
| `SORTBY(list, by, [order], more ..)` | list | in the order of other lists |
| `UNIQUE(list, [by_column], [once])` | list | every row once; once: only those that are there a single time |
| `TAKE(list, [rows], [columns])` | list | the first rows and columns, below 0 the last |
| `DROP(list, [rows], [columns])` | list | without the first rows and columns, below 0 the last |
| `CHOOSEROWS(list, row ..)` | list | some rows, below 0 from the end |
| `CHOOSECOLS(list, column ..)` | list | some columns, below 0 from the end |
| `VSTACK(list ..)` | list | one below the other |
| `HSTACK(list ..)` | list | one beside the other |
| `TOCOL(list, [leave_out], [by_column])` | list | all in one column; leave out 1 blanks, 2 errors, 3 both |
| `TOROW(list, [leave_out], [by_column])` | list | all in one row |
| `WRAPROWS(list, count, [other])` | list | rows of so many values |
| `WRAPCOLS(list, count, [other])` | list | columns of so many values |
| `EXPAND(list, [rows], [columns], [other])` | list | as large as this, filled up |
| `TRIMRANGE(list, [rows], [columns])` | list | without blank rows and columns at the ends |
| `RANDARRAY([rows], [columns], [from], [to], [whole])` | list | numbers by chance |
| `TEXTSPLIT(text, columns, [rows], [skip_blank], [any_case], [other])` | list | the parts of a text between marks |
| `ARRAYTOTEXT(list, [strict])` | text | a list as one text |
| `FREQUENCY(numbers, ends)` | list | how many numbers lie up to each of these ends |
| `MODE.MULT(numbers)` | list | all of the most frequent numbers |
| `MAP(list .., function)` | list | a function for every value: MAP([a], [b], LAMBDA(x, y, x + y)) |
| `REDUCE(start, list, function)` | any | one result of all values: REDUCE(0, [a], LAMBDA(sum, x, sum + x)) |
| `SCAN(start, list, function)` | list | the same with every step |
| `BYROW(list, function)` | list | a function for every row: BYROW(Sales, LAMBDA(r, COUNT(r))) |
| `BYCOL(list, function)` | list | a function for every column |
| `MAKEARRAY(rows, columns, function)` | list | a list worked out from row and column |
| `GROUPBY(fields, values, function, [headers], [totals], [order], [keep], [relation])` | list | one row for every value of the fields: GROUPBY([region], [amount], SUM) |
| `PIVOTBY(rows, columns, values, function, [headers], [row_totals], [row_order], [column_totals], [column_order], [keep], [share_of])` | list | one row and one column for every value of the fields |

## Signal

| Function | Gives | |
|---|---|---|
| `FFT(list)` | object | the Fourier transform |
| `IFFT(list)` | object | its inverse |
| `SPECTRUM(list)` | object | how strong every frequency is |
| `CONVOLVE(a, b)` | object | folds two lists |
| `RFFT(list)` | object | the half of the Fourier transform that real numbers need |
| `IRFFT(list, [count])` | object | its inverse |
| `FFT2(matrix)` | object | the Fourier transform of a picture |
| `IFFT2(matrix)` | object | its inverse |
| `FFTSHIFT(list, [axis])` | object | frequency 0 in the middle |
| `IFFTSHIFT(list, [axis])` | object | back again |
| `FFTFREQ(count, [distance])` | object | the frequencies of FFT |
| `RFFTFREQ(count, [distance])` | object | the frequencies of RFFT |
| `DCT(list, [axis], [plain])` | object | the cosine transform |
| `IDCT(list, [axis], [plain])` | object | its inverse |
| `SIGNAL.HILBERT(list)` | object | the analytic signal |
| `SIGNAL.ENVELOPE(list)` | object | how strong it is at every moment |
| `SIGNAL.WINDOW(kind, count, [number], [goes_on])` | object | a window: hann, hamming, blackman, kaiser .. |
| `SIGNAL.FILTER(b, a, list, [axis])` | object | a filter with the numbers b and a |
| `SIGNAL.FILTFILT(b, a, list, [axis])` | object | the filter there and back, without delay |
| `SIGNAL.BUTTER(order, frequency, [kind], [rate])` | object | a Butterworth filter: low, high, band, stop |
| `SIGNAL.FIRWIN(count, frequency, [kind], [rate], [window])` | object | a filter without feedback, with a window |
| `SIGNAL.FREQZ(b, a, [count])` | object | what a filter does to every frequency |
| `SIGNAL.SAVGOL(list, window, degree, [axis])` | object | smoothed with polynomials |
| `SIGNAL.MEDFILT(list, [window], [axis])` | object | smoothed with the middle value |
| `SIGNAL.DETREND(list, [kind], [axis])` | object | without its trend: linear, constant |
| `SIGNAL.UNWRAP(list, [axis])` | object | angles without jumps |
| `SIGNAL.RESAMPLE(list, count, [axis])` | object | another number of points for the same time |
| `SIGNAL.PERIODOGRAM(list, [rate])` | object | the power of every frequency |
| `SIGNAL.WELCH(list, [rate], [size], [window])` | object | the same as the mean of parts |
| `SIGNAL.FIND_PEAKS(list, [height], [distance], [prominence])` | object | the tops of a curve |
| `SIGNAL.CORRELATE(a, b, [part])` | object | how alike they are when moved: full, same, valid |
| `SIGNAL.CONVOLVE(a, b, [part])` | object | folded: full, same, valid |

## Date

| Function | Gives | |
|---|---|---|
| `TODAY()` | date | the date of today |
| `NOW()` | datetime | date and time |
| `DATE(year, month, day)` | date | a date; month 14 is February of the next year |
| `TIME(hour, minute, second)` | number | a time as a part of a day |
| `DATEVALUE(text)` | date | the date in a text |
| `TIMEVALUE(text)` | number | the time in a text as a part of a day |
| `YEAR(date)` | number | the year |
| `MONTH(date)` | number | the month, 1 to 12 |
| `DAY(date)` | number | the day of the month |
| `HOUR(time)` | number | the hour |
| `MINUTE(time)` | number | the minute |
| `SECOND(time)` | number | the second |
| `QUARTER(date)` | number | the quarter, 1 to 4 |
| `WEEKDAY(date, [kind])` | number | the day of the week |
| `WEEKNUM(date, [kind])` | number | the week of the year |
| `ISOWEEKNUM(date)` | number | the week of the year as ISO counts |
| `DAYS(end, start)` | number | days between two dates |
| `DAYS360(start, end, [european])` | number | the same with months of 30 days |
| `EDATE(date, months)` | date | so many months later |
| `EOMONTH(date, months)` | date | the last day of a month |
| `DATEDIF(start, end, unit)` | number | whole years, months or days between: Y, M, D, YM, MD, YD |
| `YEARFRAC(start, end, [basis])` | number | years between, with a fraction |
| `NETWORKDAYS(start, end, [holidays])` | number | working days between |
| `NETWORKDAYS.INTL(start, end, [weekend], [holidays])` | number | the same with other weekends: 1 to 7, 11 to 17, or seven digits from Monday, 1 for a free day |
| `WORKDAY(start, days, [holidays])` | date | so many working days later |
| `WORKDAY.INTL(start, days, [weekend], [holidays])` | date | the same with other weekends |
| `DATETRUNC(unit, date)` | datetime | the begin of its year, quarter, month, week, day, hour |

## Lookup

| Function | Gives | |
|---|---|---|
| `XLOOKUP(value, keys, results, [other], [match], [search])` | any | finds a value in one column and gives the other one; match -1: or the next smaller, 1: or the next larger, 2: with * and ?; search -1: the last one of several |
| `VLOOKUP(value, table, column, [nearest])` | any | finds a value in the first column of a table |
| `LOOKUP(value, keys, [results])` | any | finds a value, or the next smaller one |
| `MATCH(value, keys, [kind])` | number | the place of a value: 0 the value itself, 1 the next smaller, -1 the next larger |
| `XMATCH(value, keys, [match], [search])` | number | the place of a value |
| `DSUM(table, column, criteria)` | number | adds up the rows that fit criteria such as {"region","amount";"East",">10"} |
| `DAVERAGE(table, column, criteria)` | number | the mean of those rows |
| `DCOUNT(table, column, criteria)` | number | how many numbers they have |
| `DCOUNTA(table, column, criteria)` | number | how many values they have |
| `DGET(table, column, criteria)` | any | the value of the only row that fits |
| `DMAX(table, column, criteria)` | any | the largest |
| `DMIN(table, column, criteria)` | any | the smallest |
| `DPRODUCT(table, column, criteria)` | number | multiplies them |
| `DSTDEV(table, column, criteria)` | number | their deviation, of a sample |
| `DSTDEVP(table, column, criteria)` | number | their deviation, of all |
| `DVAR(table, column, criteria)` | number | their variance, of a sample |
| `DVARP(table, column, criteria)` | number | their variance, of all |
| `INDEX(results, place, [column])` | any | the value at a place, also of MATCH |
| `ROW()` | number | the number of the row, from 1 |
| `HLOOKUP(value, table, row, [nearest])` | any | finds a value in the first row, which are the names of a table, and gives the one so many rows below |
| `COLUMN(column)` | number | the number of a column in its table |
| `ROWS(column)` | number | how many rows |
| `COLUMNS(table)` | number | how many columns |

## Record

| Function | Gives | |
|---|---|---|
| `STRUCT(name, value ..)` | object | a record |
| `STRUCT.GET(record, field, [other])` | any | a field |
| `STRUCT.SET(record, field, value)` | object | with another value in a field |
| `STRUCT.HAS(record, field)` | logical | it has this field |
| `STRUCT.KEYS(record)` | object | its fields |
| `STRUCT.VALUES(record)` | object | its values |
| `STRUCT.MERGE(a, b)` | object | both together; b wins |
| `STRUCT.PICK(record, field ..)` | object | only these fields |
| `STRUCT.OMIT(record, field ..)` | object | without these fields |
| `JSON.GET(document, path)` | any | what stands at a path such as $.a[0] |
| `ENUM.NAME(names, number)` | text | the name at a place, from 0 |
| `ENUM.VALUE(names, name)` | number | the place of a name |
| `ENUM.PARSE(names, text)` | text | the name, whatever its capitals |
| `FRAC(above, [below])` | text | a fraction such as 3/4 |
| `FRAC.NUM(fraction)` | number | above the line |
| `FRAC.DEN(fraction)` | number | below the line |
| `FRAC.REDUCE(fraction)` | text | as simple as possible |
| `FRAC.TO_FLOAT(fraction)` | number | as a number |
| `FRAC.ADD(a, b)` | text | adds |
| `FRAC.SUB(a, b)` | text | subtracts |
| `FRAC.MUL(a, b)` | text | multiplies |
| `FRAC.DIV(a, b)` | text | divides |

## Graph

| Function | Gives | |
|---|---|---|
| `GRAPH.FROM_EDGES(edges, [nodes], [directed])` | object | a graph from rows of source and target |
| `GRAPH.NODES(graph)` | object | its nodes |
| `GRAPH.EDGES(graph)` | object | its edges |
| `GRAPH.NODE_COUNT(graph)` | number | how many nodes |
| `GRAPH.EDGE_COUNT(graph)` | number | how many edges |
| `GRAPH.DEGREE(graph, node)` | number | how many edges a node has |
| `GRAPH.IN_DEGREE(graph, node)` | number | how many come in |
| `GRAPH.OUT_DEGREE(graph, node)` | number | how many go out |
| `GRAPH.NEIGHBORS(graph, node, [way])` | object | the nodes beside it: out, in or both |
| `GRAPH.IS_DIRECTED(graph)` | logical | its edges have a direction |
| `GRAPH.IS_DAG(graph)` | logical | directed and without circles |
| `GRAPH.SHORTEST_PATH(graph, from, to, [weight])` | object | the shortest way and its cost |
| `GRAPH.BFS(graph, start)` | object | nodes by their distance |
| `GRAPH.DFS(graph, start)` | object | nodes, deep first |
| `GRAPH.TOPO_SORT(graph)` | object | every node behind those that lead to it |
| `GRAPH.CONNECTED_COMPONENTS(graph)` | object | the parts that hang together |
| `GRAPH.STRONG_COMPONENTS(graph)` | object | parts in which every node leads to every other |
| `GRAPH.PAGERANK(graph, [damping])` | object | how important every node is |
| `GRAPH.BETWEENNESS(graph)` | object | how many shortest ways lead through a node |
| `GRAPH.SUBGRAPH(graph, nodes)` | object | only these nodes |
| `GRAPH.TO_ADJ_MATRIX(graph, [weight])` | object | as a matrix |

## Film

| Function | Gives | |
|---|---|---|
| `MEDIA.PACKETS(file, [stream], [most])` | object | time, size and place of the packets |
| `MEDIA.KEYFRAMES(file, [stream])` | object | the seconds from which it can be played |
| `VIDEO.CROSSFADE(video, next, [seconds])` | object | one passes into the other |
| `VIDEO.FADE(video, [in], [out], [colour])` | object | out of black and into it |
| `VIDEO.OVERLAY(video, upper, [x], [y], [from], [seconds], [seen])` | object | a picture or film on a film |
| `VIDEO.TITLE(video, text, [from], [seconds], [size], [colour])` | object | words in the middle |
| `VIDEO.SUBTITLES(video, text, [size], [colour])` | object | an SRT or VTT text |
| `VIDEO.LOOP(video, times)` | object | again and again |
| `VIDEO.FREEZE(video, at, seconds)` | object | stands still for a while |
| `VIDEO.PICK(video, numbers)` | object | the pictures of these numbers |
| `VIDEO.STACK(video, other, [way])` | object | h side by side, v one below the other |
| `VIDEO.CONTACT_SHEET(video, [count], [columns], [width])` | object | many small pictures in one |
| `VIDEO.BACKGROUND(video, [most])` | object | without what moves |
| `VIDEO.MOTION(video)` | object | how much changes from picture to picture |
| `VIDEO.TIMESTAMPS(video)` | object | the second of every picture |
| `VIDEO.DIFFERENCE(video, [step])` | object | only what has changed |
| `VIDEO.TRACK(video, x, y, width, height, [reach])` | object | where a thing goes |
| `VIDEO.AUDIO(video)` | object | the sound of an AVI film |
| `VIDEO.WITH_AUDIO(video, audio, [quality])` | object | a film with sound, as AVI |

## Tree

| Function | Gives | |
|---|---|---|
| `TREE.FROM_NODES(nodes)` | object | a tree from rows of id and parent |
| `TREE.ROOT(tree)` | any | the top |
| `TREE.PARENT(tree, node)` | any | the node above |
| `TREE.CHILDREN(tree, node)` | object | the nodes right below |
| `TREE.ANCESTORS(tree, node)` | object | all above |
| `TREE.DESCENDANTS(tree, node)` | object | all below |
| `TREE.LEAVES(tree, [node])` | object | nodes with nothing below |
| `TREE.DEPTH(tree, node)` | number | steps from the top |
| `TREE.HEIGHT(tree, [node])` | number | steps to the deepest node |
| `TREE.SIZE(tree, [node])` | number | how many nodes |
| `TREE.LCA(tree, a, b)` | any | the lowest node above both |
| `TREE.PREORDER(tree)` | object | every node before those below it |
| `TREE.POSTORDER(tree)` | object | every node behind those below it |
| `TREE.LEVELORDER(tree)` | object | level by level |
| `TREE.PATH(tree, node)` | object | from the top to a node |
| `TREE.SUBTREE(tree, node)` | object | a node with all below it |
| `TREE.TO_GRAPH(tree)` | object | as a graph |
| `TREE.TO_JSON(tree)` | object | as JSON |

## Logic

| Function | Gives | |
|---|---|---|
| `IF(test, then, [else])` | any | one of two values |
| `IFS(test, value ..)` | any | the value of the first test that holds |
| `SWITCH(value, case, result ..)` | any | the result of the case that is equal; one more value at the end: for all others |
| `IFERROR(value, other)` | any | another value where there is an error |
| `IFNA(value, other)` | any | another value where nothing was found |
| `AND(test ..)` | logical | all of them hold |
| `OR(test ..)` | logical | one of them holds |
| `XOR(test ..)` | logical | an odd number of them holds |
| `NOT(test)` | logical | the opposite |
| `TRUE()` | logical | yes |
| `FALSE()` | logical | no |
| `LET(name, value .., formula)` | any | gives names to values |
| `LAMBDA(name .., formula)` | any | a function of your own: LAMBDA(x, y, x + y)(1, 2), or given a name with LET; a name in [ ] may be left out |
| `ISOMITTED(name)` | logical | this name of a LAMBDA was left out |
| `CHOOSE(number, value ..)` | any | the value at this place |

## Loss

| Function | Gives | |
|---|---|---|
| `LOSS.MSE(said, true, [reduction])` | any | squared differences |
| `LOSS.MAE(said, true, [reduction])` | any | differences without sign |
| `LOSS.HUBER(said, true, [delta], [reduction])` | any | squares near, straight far away |
| `LOSS.SMOOTH_L1(said, true, [beta], [reduction])` | any | the same, divided by beta |
| `LOSS.BCE(said, true, [reduction])` | any | yes or no, from probabilities |
| `LOSS.BCE_LOGITS(said, true, [reduction])` | any | yes or no, from numbers before the sigmoid |
| `LOSS.KL(said, true, [reduction])` | any | the divergence of Kullback and Leibler; the sum |
| `LOSS.HINGE(said, sign, [margin], [reduction])` | any | distances for 1, at least the margin for -1 |
| `LOSS.SOFT_MARGIN(said, sign, [reduction])` | any | ln(1 + e^(-sign said)) |
| `LOSS.POISSON(said, true, [reduction])` | any | counts, from the logarithm of their mean |
| `LOSS.GAUSSIAN(said, true, variance, [reduction])` | any | with an own variance for each |
| `LOSS.CROSS_ENTROPY(said, class, [smoothing], [reduction])` | any | classes, from numbers before SOFTMAX |
| `LOSS.NLL(said, class, [reduction])` | any | classes, from LOG_SOFTMAX |
| `LOSS.TRIPLET(anchor, near, far, [margin], [reduction])` | any | nearer to one than to the other |
| `LOSS.COSINE(a, b, sign, [margin], [reduction])` | any | the same direction for 1, another for -1 |

## Information

| Function | Gives | |
|---|---|---|
| `ISBLANK(value)` | logical | nothing is there |
| `ISERROR(value)` | logical | it cannot be worked out |
| `ISERR(value)` | logical | it cannot be worked out |
| `ISNA(value)` | logical | nothing was found |
| `ISNUMBER(value)` | logical | it is a number |
| `ISTEXT(value)` | logical | it is a text |
| `ISNONTEXT(value)` | logical | it is no text |
| `ISLOGICAL(value)` | logical | it is yes or no |
| `ISEVEN(number)` | logical | an even number |
| `ISODD(number)` | logical | an odd number |
| `N(value)` | number | as a number |
| `NA()` | any | the error that nothing was found |
| `TYPE(value)` | number | 1 number, 2 text, 4 yes or no, 16 error, 64 list |
| `TYPENAME(value)` | text | the type of a value |

## Curve

| Function | Gives | |
|---|---|---|
| `CURVE.TRAPEZOID(y, [x], [axis])` | any | the area below a curve |
| `CURVE.SIMPSON(y, [x], [axis])` | any | the area with parabolas |
| `CURVE.CUMTRAPZ(y, [x], [axis])` | object | the area so far |
| `CURVE.GRADIENT(y, [x], [axis])` | object | the slope at every point |
| `CURVE.INTERP(at, x, y)` | object | straight lines between points |
| `CURVE.SPLINE(at, x, y, [ends])` | object | a smooth cubic curve: not-a-knot, natural, clamped |
| `CURVE.PCHIP(at, x, y)` | object | a smooth curve that never swings over |
| `POLY.FIT(x, y, degree)` | object | the polynomial nearest to the points, largest power first |
| `POLY.VAL(polynomial, at)` | object | its values |
| `POLY.ROOTS(polynomial)` | object | its zeros |
| `POLY.FROM_ROOTS(zeros)` | object | the polynomial with these zeros |
| `POLY.DERIVE(polynomial, [times])` | object | its slope |
| `POLY.INTEGRATE(polynomial, [constant])` | object | its integral |
| `POLY.DIVIDE(a, b)` | object | quotient and remainder |

## Complex

| Function | Gives | |
|---|---|---|
| `CPX(real, [imaginary])` | object | a complex number |
| `CPX.POLAR(length, angle)` | object | from length and angle |
| `CPX.RE(number)` | number | the real part |
| `CPX.IM(number)` | number | the imaginary part |
| `CPX.ABS(number)` | number | the length |
| `CPX.ARG(number)` | number | the angle |
| `CPX.CONJ(number)` | object | mirrored |
| `CPX.EXP(number)` | object | e to it |
| `CPX.LOG(number)` | object | logarithm |
| `CPX.SQRT(number)` | object | square root |
| `CPX.SIN(number)` | object | sine |
| `CPX.COS(number)` | object | cosine |
| `CPX.POW(number, power)` | object | to a power |

## Machine

| Function | Gives | |
|---|---|---|
| `SM.STATES(machine)` | object | its states |
| `SM.EVENTS(machine)` | object | its events |
| `SM.INITIAL(machine)` | any | the start state |
| `SM.ACCEPTING(machine)` | object | its end states |
| `SM.IS_DETERMINISTIC(machine)` | logical | every event has one transition |
| `SM.REACHABLE_STATES(machine)` | object | states that can be reached |
| `SM.DEAD_STATES(machine)` | object | states from which no end is reached |
| `SM.STEP(machine, state, event)` | any | the state after an event |
| `SM.RUN(machine, events, [state])` | any | the state after a list of events |
| `SM.TRACE(machine, events, [state])` | object | every step |
| `SM.ACCEPTS(machine, events, [state])` | logical | the events lead to an end state |
| `SM.CAN_REACH(machine, from, to)` | logical | there is a way |

---

[Back to the overview](README.md)
